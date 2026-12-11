/**
 * @file AppSignature.h
 * @brief Official app signatures (ECDSA P-256 / SHA-256)
 *
 * An official Lua app carries one extra line, anywhere in the file (the signing tool
 * appends it at the end so the 480-byte header parser is unaffected):
 *
 *     -- @signature: <base64 DER ECDSA signature>
 *
 * The signature covers the file's exact bytes with that whole line (including its line
 * ending) removed. Only the public key is in the firmware; the private key stays with the
 * cydOS maintainer (tools/sign_app.py). Verified apps run in trusted memory mode
 * (see MemoryGuard::setTrustedMode).
 */

#pragma once

namespace core {

class AppSignature {
public:
    enum class Result { UNSIGNED, VALID, INVALID };

    /// Stream-hash the script at `path` (LittleFS path or /sd/...) and check its signature.
    static Result verifyFile(const char* path);
};

} // namespace core
