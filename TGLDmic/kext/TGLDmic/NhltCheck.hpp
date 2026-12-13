// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// NHLT checks for the MSI hardware gate (task 8.3, Requirement 7.1). Pure:
// no IOKit, no libc, no heap; used by TGLDmic.cpp and by tests/host_nhlt.cpp.
//
// Source selection: the kernel ACPI table (IOACPIPlatformDevice::
// getACPITableData("NHLT", 0), which forwards to the IOACPIPlatformExpert) is
// the primary source. An "NHLT"/"nhlt" IORegistry data property is only a
// fallback: when the ACPI table exists it is used even if it fails
// validation, so a registry-injected blob can never replace a real table.
//
// Header validation follows tools/nhlt.py parse_nhlt(strict=True) (header
// length checked before the checksum, whole-table byte sum 0 mod 256) plus the
// "NHLT" signature check of tools/parse-nhlt.py. The kernel buffer may be
// longer than the table, so the declared length must fit inside it and the
// table is the declared span; tools/nhlt.py's file is exactly that span.
#pragma once
#include <stdint.h>
#include "EnhancedChecks.hpp"
#include "Sha256.hpp"

namespace NhltCheck {

constexpr uint32_t kAcpiHeaderBytes = 36;                    // struct acpi_table_header
constexpr uint32_t kMinTableBytes = kAcpiHeaderBytes + 1;    // + endpoint_count (offset 36)

enum class Header : uint8_t { Ok, TooShort, BadSignature, BadLength, BadChecksum };

inline const char *headerName(Header h) {
    switch (h) {
        case Header::Ok:           return "ok";
        case Header::TooShort:     return "shorter than the 36-byte ACPI header plus endpoint count";
        case Header::BadSignature: return "signature is not NHLT";
        case Header::BadLength:    return "header length below 37 or beyond the data";
        case Header::BadChecksum:  return "checksum: table byte sum is not 0 mod 256";
    }
    return "unknown";
}

inline uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
inline uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// bufLen is the number of bytes available (the OSData length). On Ok,
// *tableLen is the header length (<= bufLen); otherwise it is 0.
inline Header validateHeader(const uint8_t *d, uint32_t bufLen, uint32_t *tableLen) {
    if (tableLen) *tableLen = 0;
    if (!d || bufLen < kMinTableBytes) return Header::TooShort;
    if (d[0] != 'N' || d[1] != 'H' || d[2] != 'L' || d[3] != 'T') return Header::BadSignature;
    const uint32_t declared = le32(d + 4);
    if (declared < kMinTableBytes || declared > bufLen) return Header::BadLength;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < declared; i++) sum = (uint8_t)(sum + d[i]);
    if (sum != 0) return Header::BadChecksum;
    if (tableLen) *tableLen = declared;
    return Header::Ok;
}

// Walk a whole NHLT table (n == header length) using the field layout of
// tools/nhlt.py: 36-byte ACPI header, endpoint_count at offset 36, endpoints
// from offset 37 (struct nhlt_endpoint "<IBBHHHIBBB", 19 bytes; caps u32 size
// + blob; formats_count u8; per format a 40-byte wav_fmt_ext + u32 config size
// + blob). True iff a PDM capture endpoint matches the MSI EP0 identity
// (Enhanced::msiNhltEp0Match). Every field is checked against the table end
// and the endpoint end before it is read.
inline bool hasMsiEp0(const uint8_t *d, uint32_t n) {
    if (!d || n < kMinTableBytes) return false;
    if (le32(d + 4) != n) return false;                  // acpi_table_header.length
    const uint8_t count = d[kAcpiHeaderBytes];
    uint32_t off = kMinTableBytes;
    for (uint32_t i = 0; i < count; i++) {
        if ((uint64_t)off + 19u > n) return false;       // nhlt_endpoint fixed prefix
        const uint32_t epLen = le32(d + off);
        if (epLen < 19u || (uint64_t)off + epLen > n) return false;
        const uint32_t epEnd = off + epLen;
        const uint8_t  linkType = d[off + 4];
        const uint16_t vendorId = le16(d + off + 6);
        const uint16_t deviceId = le16(d + off + 8);
        const uint8_t  direction = d[off + 17];
        uint32_t p = off + 19u;
        if ((uint64_t)p + 4u > epEnd) return false;      // endpoint caps size
        const uint32_t capSize = le32(d + p); p += 4u;
        if ((uint64_t)p + capSize > epEnd) return false;
        p += capSize;
        if ((uint64_t)p + 1u > epEnd) return false;      // formats count
        const uint8_t fmtCount = d[p]; p += 1u;
        for (uint32_t j = 0; j < fmtCount; j++) {
            if ((uint64_t)p + 40u > epEnd) return false; // wav_fmt_ext (18 + 22)
            const uint16_t channels = le16(d + p + 2);
            const uint32_t sps = le32(d + p + 4);
            const uint32_t cfgAt = p + 40u;
            if ((uint64_t)cfgAt + 4u > epEnd) return false;  // format config size
            const uint32_t cfgSize = le32(d + cfgAt);
            const uint64_t next = (uint64_t)cfgAt + 4u + cfgSize;
            if (next > epEnd) return false;
            if (Enhanced::msiNhltEp0Match(linkType, vendorId, deviceId, direction, channels, sps))
                return true;
            p = (uint32_t)next;
        }
        off = epEnd;
    }
    return false;
}

enum class Source : uint8_t { None, Acpi, Registry };

inline const char *sourceName(Source s) {
    switch (s) {
        case Source::Acpi:     return "acpi";
        case Source::Registry: return "registry";
        case Source::None:     return "none";
    }
    return "none";
}

struct Selected {
    Source source;
    const uint8_t *data;
    uint32_t length;
};

// A present ACPI table (non-null) always wins, valid or not; the registry blob
// is used only when the kernel has no NHLT table.
inline Selected select(const uint8_t *acpi, uint32_t acpiLen, const uint8_t *registry, uint32_t registryLen) {
    if (acpi) return { Source::Acpi, acpi, acpiLen };
    if (registry) return { Source::Registry, registry, registryLen };
    return { Source::None, nullptr, 0 };
}

struct Result {
    Header header;
    bool ep0Match;          // the gate factor: header Ok and MSI EP0 present
    uint32_t declaredLen;   // header length field (0 if fewer than 8 bytes)
    uint32_t tableLen;      // validated table span (0 unless header Ok)
    uint8_t checksum;       // header checksum byte (0 if fewer than 10 bytes)
};

inline Result evaluate(const uint8_t *d, uint32_t bufLen) {
    Result r { Header::TooShort, false, 0, 0, 0 };
    if (d && bufLen >= 8u) r.declaredLen = le32(d + 4);
    if (d && bufLen >= 10u) r.checksum = d[9];
    r.header = validateHeader(d, bufLen, &r.tableLen);
    if (r.header == Header::Ok) r.ep0Match = hasMsiEp0(d, r.tableLen);
    return r;
}

// SHA-256 of the table span as lower-case hex (outHex, 65 bytes) and whether
// it equals expectedHex. Reported only; the gate is the EP0 identity, since a
// firmware update may change the table bytes.
inline bool sha256Equals(const uint8_t *d, uint32_t n, const char *expectedHex, char outHex[65]) {
    uint8_t digest[32];
    Sha256::hash(d, n, digest);
    Sha256::toHex(digest, outHex);
    return Sha256::equalsHex(digest, expectedHex);
}

}  // namespace NhltCheck
