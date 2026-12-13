// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host test for NhltCheck.hpp (task 8.3 hardware fix): header validation, MSI
// EP0 match and ACPI-before-registry selection, against the real MSI NHLT
// captured on Linux and corrupted copies of it.
//
//   host_nhlt [NHLT.bin]
// Default path (run from the fork root, as scripts/build-all.sh does):
//   ../../evidence/msi-hackintosh-diagnostics-20261211-2144/04-acpi/NHLT.bin
#include "NhltCheck.hpp"
#include "MsiDmicProfile.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using NhltCheck::Header;
using NhltCheck::Source;
using Bytes = std::vector<uint8_t>;

static Bytes readFile(const char *path) {
    Bytes b;
    FILE *f = fopen(path, "rb");
    if (!f) return b;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
    fclose(f);
    return b;
}

// Re-seal the checksum byte (offset 9) so the whole table sums to 0 mod 256.
static void reseal(Bytes &b) {
    b[9] = 0;
    uint8_t s = 0;
    for (uint8_t v : b) s = (uint8_t)(s + v);
    b[9] = (uint8_t)(0x100 - s);
}

static Header header(const Bytes &b, uint32_t *len = nullptr) {
    uint32_t l = 0;
    Header h = NhltCheck::validateHeader(b.data(), (uint32_t)b.size(), &l);
    if (len) *len = l;
    return h;
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1]
        : "../../evidence/msi-hackintosh-diagnostics-20261211-2144/04-acpi/NHLT.bin";
    const Bytes real = readFile(path);
    if (real.empty()) { fprintf(stderr, "host_nhlt: cannot read %s\n", path); return 1; }
    assert(real.size() == MsiDmic::nhltLinuxBytes);

    // --- Real MSI table: valid, EP0 match, Linux hash -----------------------
    uint32_t len = 0;
    assert(header(real, &len) == Header::Ok && len == real.size());
    NhltCheck::Result r = NhltCheck::evaluate(real.data(), (uint32_t)real.size());
    assert(r.header == Header::Ok && r.ep0Match);
    assert(r.declaredLen == 3918u && r.tableLen == 3918u && r.checksum == real[9]);
    assert(real[36] == 3);                                 // endpoint_count at offset 36 (EP0..EP2)
    char hex[65];
    assert(NhltCheck::sha256Equals(real.data(), r.tableLen, MsiDmic::nhltLinuxSha256, hex));
    assert(strcmp(hex, MsiDmic::nhltLinuxSha256) == 0);

    // A kernel buffer longer than the table: the declared span is the table.
    Bytes padded = real; padded.resize(real.size() + 64, 0xA5);
    r = NhltCheck::evaluate(padded.data(), (uint32_t)padded.size());
    assert(r.header == Header::Ok && r.ep0Match && r.tableLen == real.size());

    // --- Bad signature -------------------------------------------------------
    Bytes sig = real; sig[0] = 'X'; reseal(sig);
    assert(header(sig) == Header::BadSignature);
    assert(!NhltCheck::evaluate(sig.data(), (uint32_t)sig.size()).ep0Match);

    // --- Bad checksum: body byte changed, and checksum byte changed -----------
    Bytes body = real; body[200] ^= 0x01;
    assert(header(body) == Header::BadChecksum);
    assert(!NhltCheck::evaluate(body.data(), (uint32_t)body.size()).ep0Match);
    Bytes ck = real; ck[9] = (uint8_t)(ck[9] + 1);
    assert(header(ck) == Header::BadChecksum);
    r = NhltCheck::evaluate(ck.data(), (uint32_t)ck.size());
    assert(!r.ep0Match && r.checksum == ck[9] && r.tableLen == 0);

    // --- Truncated / bad length ---------------------------------------------
    Bytes cut(real.begin(), real.end() - 1);               // data shorter than declared
    assert(header(cut) == Header::BadLength);
    assert(!NhltCheck::evaluate(cut.data(), (uint32_t)cut.size()).ep0Match);
    Bytes tiny(real.begin(), real.begin() + 36);           // header only, no endpoint count
    assert(header(tiny) == Header::TooShort);
    Bytes small = real; small[4] = 36; small[5] = small[6] = small[7] = 0; reseal(small);
    assert(header(small) == Header::BadLength);            // declared length below 37
    assert(header(Bytes()) == Header::TooShort);
    assert(NhltCheck::validateHeader(nullptr, 100, &len) == Header::TooShort && len == 0);

    // A shortened but internally consistent table (EP0 cut, length + checksum
    // fixed): the header passes, the bounds-checked walk refuses it.
    Bytes shrunk(real.begin(), real.begin() + 600);
    shrunk[4] = (uint8_t)(600 & 0xFF); shrunk[5] = (uint8_t)(600 >> 8); shrunk[6] = shrunk[7] = 0;
    reseal(shrunk);
    r = NhltCheck::evaluate(shrunk.data(), (uint32_t)shrunk.size());
    assert(r.header == Header::Ok && !r.ep0Match);

    // --- EP0 device changed (valid header, re-sealed) -----------------------
    const uint32_t ep0 = NhltCheck::kMinTableBytes;        // first endpoint at offset 37
    assert(real[ep0 + 4] == 2 && NhltCheck::le16(&real[ep0 + 8]) == 0xAE20);  // PDM, MSI EP0
    Bytes dev = real; dev[ep0 + 8] = 0x21; reseal(dev);    // 0xAE20 -> 0xAE21
    r = NhltCheck::evaluate(dev.data(), (uint32_t)dev.size());
    assert(r.header == Header::Ok && !r.ep0Match);
    assert(!NhltCheck::sha256Equals(dev.data(), r.tableLen, MsiDmic::nhltLinuxSha256, hex));
    Bytes dir = real; dir[ep0 + 17] = 0; reseal(dir);      // capture -> render
    assert(!NhltCheck::evaluate(dir.data(), (uint32_t)dir.size()).ep0Match);

    // --- Source selection: a registry blob never overrides an ACPI table ----
    NhltCheck::Selected s = NhltCheck::select(dev.data(), (uint32_t)dev.size(), real.data(), (uint32_t)real.size());
    assert(s.source == Source::Acpi && s.data == dev.data());
    assert(!NhltCheck::evaluate(s.data, s.length).ep0Match);  // the bad ACPI table decides
    s = NhltCheck::select(sig.data(), (uint32_t)sig.size(), real.data(), (uint32_t)real.size());
    assert(s.source == Source::Acpi && NhltCheck::evaluate(s.data, s.length).header == Header::BadSignature);
    s = NhltCheck::select(real.data(), (uint32_t)real.size(), dev.data(), (uint32_t)dev.size());
    assert(s.source == Source::Acpi && NhltCheck::evaluate(s.data, s.length).ep0Match);
    s = NhltCheck::select(nullptr, 0, real.data(), (uint32_t)real.size());
    assert(s.source == Source::Registry && NhltCheck::evaluate(s.data, s.length).ep0Match);
    s = NhltCheck::select(nullptr, 0, nullptr, 0);
    assert(s.source == Source::None && s.data == nullptr && s.length == 0);
    assert(!NhltCheck::evaluate(s.data, s.length).ep0Match);
    assert(strcmp(NhltCheck::sourceName(Source::Acpi), "acpi") == 0);
    assert(strcmp(NhltCheck::sourceName(Source::Registry), "registry") == 0);
    assert(strcmp(NhltCheck::sourceName(Source::None), "none") == 0);

    // --- Every truncation of the real table is refused without overrun ------
    for (size_t n = 0; n < real.size(); n++) {
        Bytes t(real.begin(), real.begin() + n);
        assert(!NhltCheck::evaluate(t.data(), (uint32_t)t.size()).ep0Match);
    }

    printf("host_nhlt: OK (%s, %zu bytes, sha256 %s)\n", path, real.size(), MsiDmic::nhltLinuxSha256);
    return 0;
}
