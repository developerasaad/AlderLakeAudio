// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host unit test for the kext's embedded SHA-256 (Sha256.hpp) used by the
// firmware integrity gate (task 8.4, Req 7.6/7.7/7.8). Compiles the exact same
// header the kernel uses and checks it against FIPS 180-4 known-answer vectors
// and, when given a path, against a real firmware image.
//
//   host_sha256                       -> run known-answer + MSI-profile checks
//   host_sha256 <file> [expected_hex] -> also hash <file>; if expected_hex is
//                                        given, assert it matches (exit!=0 on fail)
//
// Build (CLT clang++, no kernel flags): see tests/test_sha256.py.
#include "Sha256.hpp"
#include "MsiDmicProfile.hpp"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

static const char *hashStr(const unsigned char *data, size_t len, char out[65]) {
    uint8_t digest[32];
    Sha256::hash(data, len, digest);
    Sha256::toHex(digest, out);
    return out;
}

int main(int argc, char **argv) {
    char hex[65];

    // FIPS 180-4 known-answer vectors.
    assert(strcmp(hashStr((const unsigned char *)"", 0, hex),
                  "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);
    assert(strcmp(hashStr((const unsigned char *)"abc", 3, hex),
                  "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
    assert(strcmp(hashStr((const unsigned char *)
                  "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, hex),
                  "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") == 0);

    // equalsHex: case-insensitive, length-checked.
    {
        uint8_t d[32];
        Sha256::hash((const unsigned char *)"abc", 3, d);
        assert(Sha256::equalsHex(d, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
        assert(Sha256::equalsHex(d, "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"));
        assert(!Sha256::equalsHex(d, "ba7816bf"));                     // too short
        assert(!Sha256::equalsHex(d, nullptr));
        assert(!Sha256::equalsHex(d, "aa7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    }

    // The MSI profile's pinned firmware hash is the known Intel-signed sof-adl.ri.
    assert(strcmp(MsiDmic::firmwareSha256,
                  "294e5a51b1d3fc4ceda57780927c2a2ec95bb5d23477f879a9fb648c6c01cb30") == 0);
    assert(MsiDmic::firmwareBytes == 525056);

    printf("sha256 known-answer vectors: OK\n");

    if (argc >= 2) {
        FILE *f = fopen(argv[1], "rb");
        if (!f) { fprintf(stderr, "cannot open %s\n", argv[1]); return 2; }
        std::vector<unsigned char> buf;
        unsigned char chunk[65536];
        size_t n;
        while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) buf.insert(buf.end(), chunk, chunk + n);
        fclose(f);
        const char *h = hashStr(buf.data(), buf.size(), hex);
        printf("%s  %s  (%zu bytes)\n", h, argv[1], buf.size());
        if (argc >= 3 && strcmp(h, argv[2]) != 0) {
            fprintf(stderr, "FAIL: expected %s\n", argv[2]);
            return 1;
        }
        // When hashing the pinned firmware, confirm the embedded SHA-256 verifier
        // would accept it against the MSI profile's pinned hash.
        uint8_t d[32];
        Sha256::hash(buf.data(), buf.size(), d);
        if (argc >= 3)
            printf("matches expected: yes\n");
        if (Sha256::equalsHex(d, MsiDmic::firmwareSha256) && buf.size() == MsiDmic::firmwareBytes)
            printf("matches MSI profile pinned firmware identity: yes\n");
    }
    return 0;
}
