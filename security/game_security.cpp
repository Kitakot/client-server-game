#include "security/game_security.h"

#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;

using Key =
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;

using PC =
    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;

using MC =
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

using CC =
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

void Check(bool ok) {
    if (!ok) {
        throw std::runtime_error("security error");
    }
}

Key Generate(int type) {
    PC context(
        EVP_PKEY_CTX_new_id(type, nullptr),
        EVP_PKEY_CTX_free);

    Check(
        context &&
        EVP_PKEY_keygen_init(context.get()) == 1);

    EVP_PKEY* raw = nullptr;

    Check(
        EVP_PKEY_keygen(context.get(), &raw) == 1);

    return Key(raw, EVP_PKEY_free);
}

Bytes Public(EVP_PKEY* key) {
    Bytes bytes(32);
    size_t size = bytes.size();

    Check(
        EVP_PKEY_get_raw_public_key(
            key,
            bytes.data(),
            &size) == 1 &&
        size == 32);

    return bytes;
}

void Append(Bytes& destination, const Bytes& source) {
    destination.insert(
        destination.end(),
        source.begin(),
        source.end());
}

Bytes Random(size_t size) {
    Bytes bytes(size);

    Check(
        RAND_bytes(
            bytes.data(),
            static_cast<int>(size)) == 1);

    return bytes;
}

Bytes Hash(const Bytes& bytes) {
    Bytes hash(32);
    unsigned size = 0;

    Check(
        EVP_Digest(
            bytes.data(),
            bytes.size(),
            hash.data(),
            &size,
            EVP_sha256(),
            nullptr) == 1 &&
        size == 32);

    return hash;
}

void W64(Bytes& bytes, uint64_t value) {
    for (int i = 7; i >= 0; --i) {
        bytes.push_back(
            static_cast<uint8_t>(value >> (i * 8)));
    }
}

uint64_t R64(const uint8_t* bytes) {
    uint64_t value = 0;

    for (int i = 0; i < 8; ++i) {
        value = (value << 8) | bytes[i];
    }

    return value;
}

bool Magic(const Bytes& bytes, int type) {
    return
        bytes.size() >= 5 &&
        bytes[0] == 'S' &&
        bytes[1] == 'G' &&
        bytes[2] == 1 &&
        bytes[3] == type;
}

int Copy(
    const Bytes& bytes,
    uint8_t* output,
    int capacity)
{
    Check(
        output &&
        capacity >= static_cast<int>(bytes.size()));

    std::copy(
        bytes.begin(),
        bytes.end(),
        output);

    return static_cast<int>(bytes.size());
}

// Результат: ciphertext || tag.
// Для одного ключа каждый nonce должен быть уникальным.
Bytes EncryptAES(
    const uint8_t* key,
    const uint8_t* nonce,
    const Bytes& aad,
    const Bytes& plaintext)
{
    CC context(
        EVP_CIPHER_CTX_new(),
        EVP_CIPHER_CTX_free);

    Check(
        context &&
        EVP_EncryptInit_ex(
            context.get(),
            EVP_aes_256_gcm(),
            nullptr,
            key,
            nonce) == 1);

    int size = 0;
    int written = 0;

    Check(
        EVP_EncryptUpdate(
            context.get(),
            nullptr,
            &size,
            aad.data(),
            static_cast<int>(aad.size())) == 1);

    Bytes output(plaintext.size() + 16);

    Check(
        EVP_EncryptUpdate(
            context.get(),
            output.data(),
            &size,
            plaintext.data(),
            static_cast<int>(plaintext.size())) == 1);

    written = size;

    Check(
        EVP_EncryptFinal_ex(
            context.get(),
            output.data() + written,
            &size) == 1);

    Check(
        written + size ==
        static_cast<int>(plaintext.size()));

    Check(
        EVP_CIPHER_CTX_ctrl(
            context.get(),
            EVP_CTRL_GCM_GET_TAG,
            16,
            output.data() + plaintext.size()) == 1);

    return output;
}

Bytes DecryptAES(
    const uint8_t* key,
    const uint8_t* nonce,
    const Bytes& aad,
    const Bytes& encrypted)
{
    Check(encrypted.size() >= 16);

    int ciphertextSize =
        static_cast<int>(encrypted.size()) - 16;

    CC context(
        EVP_CIPHER_CTX_new(),
        EVP_CIPHER_CTX_free);

    Check(
        context &&
        EVP_DecryptInit_ex(
            context.get(),
            EVP_aes_256_gcm(),
            nullptr,
            key,
            nonce) == 1);

    int size = 0;

    Check(
        EVP_DecryptUpdate(
            context.get(),
            nullptr,
            &size,
            aad.data(),
            static_cast<int>(aad.size())) == 1);

    Bytes plaintext(
        static_cast<size_t>(ciphertextSize) + 16);

    Check(
        EVP_DecryptUpdate(
            context.get(),
            plaintext.data(),
            &size,
            encrypted.data(),
            ciphertextSize) == 1);

    int written = size;

    Check(
        EVP_CIPHER_CTX_ctrl(
            context.get(),
            EVP_CTRL_GCM_SET_TAG,
            16,
            const_cast<uint8_t*>(
                encrypted.data() + ciphertextSize)) == 1);

    if (
        EVP_DecryptFinal_ex(
            context.get(),
            plaintext.data() + written,
            &size) != 1)
    {
        OPENSSL_cleanse(
            plaintext.data(),
            plaintext.size());

        throw std::runtime_error("AUTH_FAIL");
    }

    Check(written + size == ciphertextSize);

    plaintext.resize(ciphertextSize);

    return plaintext;
}

struct Session {
    bool server;
    bool derived = false;
    bool ready = false;

    Key identity{nullptr, EVP_PKEY_free};
    Key ephemeral{nullptr, EVP_PKEY_free};

    Bytes ch;
    Bytes sh;
    Bytes sid;
    Bytes transcriptHash;

    std::array<uint8_t, 72> material{};

    uint64_t tx = 0;
    uint64_t highest = 0;
    uint64_t bitmap = 0;

    bool seen = false;

    const std::chrono::steady_clock::time_point born =
        std::chrono::steady_clock::now();

    Session(
        bool isServer,
        const uint8_t* key)
        : server(isServer)
    {
        Check(key);

        identity.reset(
            server
                ? EVP_PKEY_new_raw_private_key(
                    EVP_PKEY_ED25519,
                    nullptr,
                    key,
                    32)
                : EVP_PKEY_new_raw_public_key(
                    EVP_PKEY_ED25519,
                    nullptr,
                    key,
                    32));

        Check(identity != nullptr);

        ephemeral = Generate(EVP_PKEY_X25519);

        if (!server) {
            ch = {'S', 'G', 1, 10, 1};

            Append(ch, Random(32));
            Append(ch, Public(ephemeral.get()));
        }
    }

    ~Session() {
        OPENSSL_cleanse(
            material.data(),
            material.size());
    }

    void Alive() const {
        auto seconds =
            std::chrono::duration_cast<
                std::chrono::seconds>(
                    std::chrono::steady_clock::now() -
                    born)
                .count();

        Check(seconds < (ready ? 600 : 10));
    }

    void Derive(
        const uint8_t* peer,
        const Bytes& transcript)
    {
        Key remote(
            EVP_PKEY_new_raw_public_key(
                EVP_PKEY_X25519,
                nullptr,
                peer,
                32),
            EVP_PKEY_free);

        PC deriveContext(
            EVP_PKEY_CTX_new(
                ephemeral.get(),
                nullptr),
            EVP_PKEY_CTX_free);

        Check(
            remote &&
            deriveContext &&
            EVP_PKEY_derive_init(
                deriveContext.get()) == 1);

        Check(
            EVP_PKEY_derive_set_peer(
                deriveContext.get(),
                remote.get()) == 1);

        struct Secret {
            std::array<uint8_t, 32> bytes{};

            ~Secret() {
                OPENSSL_cleanse(
                    bytes.data(),
                    bytes.size());
            }
        } secret;

        size_t size = secret.bytes.size();

        Check(
            EVP_PKEY_derive(
                deriveContext.get(),
                secret.bytes.data(),
                &size) == 1 &&
            size == 32);

        Check(
            std::any_of(
                secret.bytes.begin(),
                secret.bytes.end(),
                [](uint8_t byte) {
                    return byte != 0;
                }));

        transcriptHash = Hash(transcript);

        PC hkdf(
            EVP_PKEY_CTX_new_id(
                EVP_PKEY_HKDF,
                nullptr),
            EVP_PKEY_CTX_free);

        Check(
            hkdf &&
            EVP_PKEY_derive_init(hkdf.get()) == 1);

        Check(
            EVP_PKEY_CTX_set_hkdf_md(
                hkdf.get(),
                EVP_sha256()) == 1);

        Check(
            EVP_PKEY_CTX_set1_hkdf_salt(
                hkdf.get(),
                transcriptHash.data(),
                32) == 1);

        Check(
            EVP_PKEY_CTX_set1_hkdf_key(
                hkdf.get(),
                secret.bytes.data(),
                32) == 1);

        const uint8_t info[] = "game-udp-v1";

        Check(
            EVP_PKEY_CTX_add1_hkdf_info(
                hkdf.get(),
                info,
                sizeof(info) - 1) == 1);

        size = material.size();

        Check(
            EVP_PKEY_derive(
                hkdf.get(),
                material.data(),
                &size) == 1 &&
            size == material.size());

        ephemeral.reset();
        derived = true;
    }

    const uint8_t* KeyFor(bool sending) const {
        bool clientToServer =
            sending ? !server : server;

        return material.data() +
            (clientToServer ? 0 : 32);
    }

    Bytes Nonce(
        bool sending,
        uint64_t counter) const
    {
        bool clientToServer =
            sending ? !server : server;

        auto prefix =
            material.data() +
            (clientToServer ? 64 : 68);

        Bytes nonce(prefix, prefix + 4);
        W64(nonce, counter);

        return nonce;
    }

    Bytes Seal(
        int kind,
        const Bytes& plaintext)
    {
        Alive();

        Check(
            derived &&
            plaintext.size() <= 1024 &&
            tx < (uint64_t{1} << 32));

        Bytes header{
            'S',
            'G',
            1,
            11,
            static_cast<uint8_t>(kind)
        };

        Append(header, sid);

        uint64_t counter = tx++;
        W64(header, counter);

        auto nonce = Nonce(true, counter);

        auto encrypted = EncryptAES(
            KeyFor(true),
            nonce.data(),
            header,
            plaintext);

        Append(header, encrypted);

        return header;
    }

    Bytes Open(const Bytes& bytes) {
        Check(
            derived &&
            Magic(bytes, 11) &&
            bytes.size() >= 45 &&
            bytes.size() <= 1069);

        Check(
            std::equal(
                sid.begin(),
                sid.end(),
                bytes.begin() + 5));

        uint64_t counter =
            R64(bytes.data() + 21);

        Check(counter < (uint64_t{1} << 32));

        if (seen && counter <= highest) {
            auto delta = highest - counter;

            Check(
                delta < 64 &&
                !(bitmap & (uint64_t{1} << delta)));
        }

        Bytes header(
            bytes.begin(),
            bytes.begin() + 29);

        Bytes ciphertext(
            bytes.begin() + 29,
            bytes.end());

        auto nonce = Nonce(false, counter);

        auto plaintext = DecryptAES(
            KeyFor(false),
            nonce.data(),
            header,
            ciphertext);

        // Replay-окно обновляется только после проверки GCM.
        if (!seen) {
            highest = counter;
            bitmap = 1;
            seen = true;
        } else if (counter > highest) {
            auto delta = counter - highest;

            bitmap =
                delta >= 64
                    ? 1
                    : (bitmap << delta) | 1;

            highest = counter;
        } else {
            bitmap |=
                uint64_t{1} << (highest - counter);
        }

        return plaintext;
    }

    Bytes Retry() {
        Alive();

        if (server || ready) {
            return {};
        }

        return derived
            ? Seal(1, transcriptHash)
            : ch;
    }

    Bytes Input(
        const Bytes& bytes,
        int& action)
    {
        Alive();
        action = 0;

        if (
            server &&
            Magic(bytes, 10) &&
            bytes.size() == 69 &&
            bytes[4] == 1)
        {
            if (!ch.empty()) {
                Check(bytes == ch);

                action = 1;
                return sh;
            }

            ch = bytes;
            sh = {'S', 'G', 1, 10, 2};

            Append(sh, Random(32));
            Append(sh, Public(ephemeral.get()));

            sid = Random(16);
            Append(sh, sid);

            Bytes transcript = ch;
            Append(transcript, sh);

            MC signing(
                EVP_MD_CTX_new(),
                EVP_MD_CTX_free);

            Check(
                signing &&
                EVP_DigestSignInit(
                    signing.get(),
                    nullptr,
                    nullptr,
                    nullptr,
                    identity.get()) == 1);

            Bytes signature(64);
            size_t size = signature.size();

            Check(
                EVP_DigestSign(
                    signing.get(),
                    signature.data(),
                    &size,
                    transcript.data(),
                    transcript.size()) == 1 &&
                size == 64);

            Derive(
                ch.data() + 37,
                transcript);

            Append(sh, signature);

            action = 1;
            return sh;
        }

        if (
            !server &&
            Magic(bytes, 10) &&
            bytes.size() == 149 &&
            bytes[4] == 2)
        {
            if (derived) {
                Check(bytes == sh);

                if (ready) {
                    return {};
                }

                action = 1;
                return Seal(1, transcriptHash);
            }

            Bytes transcript = ch;

            transcript.insert(
                transcript.end(),
                bytes.begin(),
                bytes.begin() + 85);

            MC verification(
                EVP_MD_CTX_new(),
                EVP_MD_CTX_free);

            Check(
                verification &&
                EVP_DigestVerifyInit(
                    verification.get(),
                    nullptr,
                    nullptr,
                    nullptr,
                    identity.get()) == 1);

            Check(
                EVP_DigestVerify(
                    verification.get(),
                    bytes.data() + 85,
                    64,
                    transcript.data(),
                    transcript.size()) == 1);

            sid.assign(
                bytes.begin() + 69,
                bytes.begin() + 85);

            Derive(
                bytes.data() + 37,
                transcript);

            sh = bytes;

            action = 1;
            return Seal(1, transcriptHash);
        }

        auto plaintext = Open(bytes);

        if (bytes[4] == 1 && server) {
            Check(plaintext == transcriptHash);

            ready = true;
            action = 1;

            return Seal(2, transcriptHash);
        }

        if (bytes[4] == 2 && !server) {
            Check(plaintext == transcriptHash);

            ready = true;
            return {};
        }

        Check(bytes[4] == 3 && ready);

        action = 2;
        return plaintext;
    }
};

}

extern "C" {

void* sg_create(
    int server,
    const uint8_t* key)
{
    try {
        return new Session(server != 0, key);
    } catch (...) {
        return nullptr;
    }
}

void sg_destroy(void* ctx) {
    delete static_cast<Session*>(ctx);
}

int sg_keygen(
    uint8_t* privateKey,
    uint8_t* publicKey)
{
    try {
        Check(privateKey && publicKey);

        auto key = Generate(EVP_PKEY_ED25519);

        size_t size = 32;

        Check(
            EVP_PKEY_get_raw_private_key(
                key.get(),
                privateKey,
                &size) == 1 &&
            size == 32);

        auto bytes = Public(key.get());

        std::copy(
            bytes.begin(),
            bytes.end(),
            publicKey);

        return 1;
    } catch (...) {
        return 0;
    }
}

int sg_ready(void* ctx) {
    try {
        Check(ctx);

        auto& session =
            *static_cast<Session*>(ctx);

        session.Alive();

        return session.ready ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

int sg_retry(
    void* ctx,
    uint8_t* output,
    int capacity)
{
    try {
        Check(ctx && capacity >= 1069);

        return Copy(
            static_cast<Session*>(ctx)->Retry(),
            output,
            capacity);
    } catch (...) {
        return -1;
    }
}

int sg_input(
    void* ctx,
    const uint8_t* data,
    int size,
    uint8_t* output,
    int capacity,
    int* action)
{
    if (action) {
        *action = 0;
    }

    try {
        Check(
            ctx &&
            data &&
            size >= 5 &&
            size <= 1069 &&
            capacity >= 1069 &&
            action);

        int resultAction = 0;

        auto result =
            static_cast<Session*>(ctx)->Input(
                Bytes(data, data + size),
                resultAction);

        int count = Copy(
            result,
            output,
            capacity);

        *action = resultAction;

        return count;
    } catch (...) {
        return -1;
    }
}

int sg_seal(
    void* ctx,
    const uint8_t* data,
    int size,
    uint8_t* output,
    int capacity)
{
    try {
        Check(
            ctx &&
            data &&
            size > 0 &&
            size <= 1024 &&
            capacity >= 1069);

        auto& session =
            *static_cast<Session*>(ctx);

        Check(session.ready);

        return Copy(
            session.Seal(
                3,
                Bytes(data, data + size)),
            output,
            capacity);
    } catch (...) {
        return -1;
    }
}

}