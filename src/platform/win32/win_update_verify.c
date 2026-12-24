#include "win_update_verify.h"
#include "win_update_key.h"
#include <bcrypt.h>
#include <stdlib.h>
#include <string.h>

/*
 * win_update_verify.c — see win_update_verify.h. The elevated update child
 * re-runs these checks on the payload it received, so nothing here may
 * depend on state the parent controls.
 */

static bool verify_with_key(const uint8_t *key_blob, size_t key_len,
                            const uint8_t *data, size_t len,
                            const uint8_t *sig, size_t sig_len)
{
    if (!key_blob || !data || !sig || sig_len != 64) return false;

    BCRYPT_ALG_HANDLE  ecdsa = NULL;
    BCRYPT_ALG_HANDLE  sha = NULL;
    BCRYPT_KEY_HANDLE  key = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    uint8_t digest[32];
    bool ok = false;

    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
            &ecdsa, BCRYPT_ECDSA_P256_ALGORITHM, NULL, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptImportKeyPair(
            ecdsa, NULL, BCRYPT_ECCPUBLIC_BLOB, &key, (PUCHAR)key_blob,
            (ULONG)key_len, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
            &sha, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(sha, &hash, NULL, 0, NULL, 0, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptHashData(hash, (PUCHAR)data, (ULONG)len, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0)))
        goto done;
    ok = BCRYPT_SUCCESS(BCryptVerifySignature(key, NULL, digest,
                                              sizeof(digest), (PUCHAR)sig,
                                              (ULONG)sig_len, 0));

done:
    if (hash) BCryptDestroyHash(hash);
    if (sha) BCryptCloseAlgorithmProvider(sha, 0);
    if (key) BCryptDestroyKey(key);
    if (ecdsa) BCryptCloseAlgorithmProvider(ecdsa, 0);
    return ok;
}

bool win_update_verify_manifest(const uint8_t *data, size_t len,
                                const uint8_t *sig, size_t sig_len)
{
    return verify_with_key(k_update_pubkey, sizeof(k_update_pubkey), data, len,
                           sig, sig_len);
}

bool win_update_sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
    BCRYPT_ALG_HANDLE  sha = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    bool ok = false;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
            &sha, BCRYPT_SHA256_ALGORITHM, NULL, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(sha, &hash, NULL, 0, NULL, 0, 0)))
        goto done;
    if (!BCRYPT_SUCCESS(BCryptHashData(hash, (PUCHAR)data, (ULONG)len, 0)))
        goto done;
    ok = BCRYPT_SUCCESS(BCryptFinishHash(hash, out, 32, 0));
done:
    if (hash) BCryptDestroyHash(hash);
    if (sha) BCryptCloseAlgorithmProvider(sha, 0);
    return ok;
}

bool win_update_pe_is_x64(const uint8_t *data, size_t len)
{
    if (!data || len < 0x40) return false;
    if (data[0] != 'M' || data[1] != 'Z') return false;
    uint32_t pe_off = 0;
    memcpy(&pe_off, data + 0x3C, sizeof(pe_off));
    if ((size_t)pe_off + 24 > len) return false;
    const uint8_t *pe = data + pe_off;
    if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) return false;
    uint16_t machine = 0;
    uint16_t chars = 0;
    memcpy(&machine, pe + 4, sizeof(machine));
    memcpy(&chars, pe + 22, sizeof(chars));
    return machine == 0x8664u && (chars & 0x2000u) == 0;
}

bool win_update_file_version(const WCHAR *path, BrdUpdateVersion *out)
{
    if (!path || !out) return false;
    DWORD size = GetFileVersionInfoSizeW(path, NULL);
    if (size == 0) return false;
    void *block = malloc(size);
    if (!block) return false;
    bool ok = false;
    if (GetFileVersionInfoW(path, 0, size, block)) {
        VS_FIXEDFILEINFO *info = NULL;
        UINT info_len = 0;
        if (VerQueryValueW(block, L"\\", (LPVOID *)&info, &info_len)
            && info && info_len >= sizeof(*info)) {
            out->major = HIWORD(info->dwFileVersionMS);
            out->minor = LOWORD(info->dwFileVersionMS);
            out->patch = HIWORD(info->dwFileVersionLS);
            out->suffix = false;
            ok = true;
        }
    }
    free(block);
    return ok;
}
