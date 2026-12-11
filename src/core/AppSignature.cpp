/**
 * @file AppSignature.cpp
 * @brief Streaming verification of official app signatures (ECDSA P-256 / SHA-256)
 */

#include "AppSignature.h"
#include "Logger.h"
#include "hal/StorageHAL.h"

#include <Arduino.h>
#include <FS.h>
#include <LittleFS.h>
#include <SD.h>
#include <string.h>

#include "mbedtls/base64.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"

namespace core {

// cydOS official app signing key (public half). The private key never enters this repo.
static const char APP_SIGNING_PUBKEY[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE4VfHLkrbDpuE6EwmOmwh/xsO03hK\n"
    "8fAauyiGEg2BgCcdaKyGTQMk++v82NqcgzBekLjmFUad3oDMnNMhpliHIQ==\n"
    "-----END PUBLIC KEY-----\n";

static const char SIG_PREFIX[] = "-- @signature:";
static constexpr size_t SIG_PREFIX_LEN = sizeof(SIG_PREFIX) - 1;

namespace {

// Feeds bytes to SHA-256 through a small buffer
struct HashSink {
    mbedtls_sha256_context ctx;
    uint8_t buf[128];
    size_t n = 0;
    void put(uint8_t c) {
        buf[n++] = c;
        if (n == sizeof(buf)) flush();
    }
    void put(const char* s, size_t len) {
        for (size_t i = 0; i < len; i++) put((uint8_t)s[i]);
    }
    void flush() {
        if (n) mbedtls_sha256_update(&ctx, buf, n);
        n = 0;
    }
};

File openForRead(const char* path) {
    if (strncmp(path, "/sd/", 4) == 0) {
        if (!StorageHAL::isSDMounted()) return File();
        return SD.open(path + 3, FILE_READ);
    }
    return LittleFS.open(path, "r");
}

} // namespace

AppSignature::Result AppSignature::verifyFile(const char* path) {
    if (!path) return Result::UNSIGNED;
    File f = openForRead(path);
    if (!f || f.isDirectory()) return Result::UNSIGNED;

    HashSink hs;
    mbedtls_sha256_init(&hs.ctx);
    mbedtls_sha256_starts(&hs.ctx, 0);

    char sigB64[160];
    size_t sigLen = 0;
    int sigLines = 0;

    bool atLineStart = true;
    bool inSigLine = false;
    size_t matched = 0;     // prefix bytes matched at the start of the current line
    uint8_t chunk[256];

    while (true) {
        int n = f.read(chunk, sizeof(chunk));
        if (n <= 0) break;
        for (int i = 0; i < n; i++) {
            char c = (char)chunk[i];
            if (inSigLine) {
                // the whole signature line (incl. its line ending) is excluded from the hash
                if (c == '\n') {
                    inSigLine = false;
                    atLineStart = true;
                } else if (c != ' ' && c != '\t' && c != '\r' && sigLen + 1 < sizeof(sigB64)) {
                    sigB64[sigLen++] = c;
                }
                continue;
            }
            if (atLineStart || matched > 0) {
                if (c == SIG_PREFIX[matched]) {
                    matched++;
                    atLineStart = false;
                    if (matched == SIG_PREFIX_LEN) {
                        inSigLine = true;
                        matched = 0;
                        sigLines++;
                    }
                    continue;
                }
                if (matched > 0) {
                    hs.put(SIG_PREFIX, matched);  // not a signature line after all
                    matched = 0;
                }
            }
            hs.put((uint8_t)c);
            atLineStart = (c == '\n');
        }
    }
    if (matched > 0) hs.put(SIG_PREFIX, matched);
    f.close();
    hs.flush();

    uint8_t hash[32];
    mbedtls_sha256_finish(&hs.ctx, hash);
    mbedtls_sha256_free(&hs.ctx);

    if (sigLines == 0) return Result::UNSIGNED;
    if (sigLines > 1 || sigLen == 0) return Result::INVALID;

    uint8_t sig[MBEDTLS_ECDSA_MAX_LEN];
    size_t sigBytes = 0;
    if (mbedtls_base64_decode(sig, sizeof(sig), &sigBytes, (const unsigned char*)sigB64, sigLen) != 0) {
        return Result::INVALID;
    }

    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    Result res = Result::INVALID;
    if (mbedtls_pk_parse_public_key(&pk, (const unsigned char*)APP_SIGNING_PUBKEY,
                                    sizeof(APP_SIGNING_PUBKEY)) == 0) {
        if (mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig, sigBytes) == 0) {
            res = Result::VALID;
        }
    }
    mbedtls_pk_free(&pk);
    return res;
}

} // namespace core
