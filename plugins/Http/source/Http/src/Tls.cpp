#include "Tls.hpp"

#ifdef ENGINE_HTTP_TLS
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>

#include <mbedtls/asn1.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/threading.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#ifdef _WIN32
#include <windows.h>
#endif
#endif

namespace eng::http::tls {

#ifdef ENGINE_HTTP_TLS
namespace {

#ifdef _WIN32
// MBEDTLS_THREADING_ALT: an SRWLOCK in the mutex's pointer-sized slot.
static_assert(sizeof(SRWLOCK) == sizeof(void*));
SRWLOCK* srw(mbedtls_threading_mutex_t* m) { return reinterpret_cast<SRWLOCK*>(&m->lock); }
void mutexInit(mbedtls_threading_mutex_t* m) { InitializeSRWLock(srw(m)), m->state = 1; }
void mutexFree(mbedtls_threading_mutex_t* m) { m->state = 0; }
int mutexLock(mbedtls_threading_mutex_t* m) { return m->state ? (AcquireSRWLockExclusive(srw(m)), 0) : MBEDTLS_ERR_THREADING_BAD_INPUT_DATA; }
int mutexUnlock(mbedtls_threading_mutex_t* m) { return m->state ? (ReleaseSRWLockExclusive(srw(m)), 0) : MBEDTLS_ERR_THREADING_BAD_INPUT_DATA; }
#endif

std::string stamp(std::chrono::system_clock::time_point t) { // X.509's "YYYYMMDDHHMMSS", UTC
    const std::time_t s = std::chrono::system_clock::to_time_t(t);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &s);
#else
    gmtime_r(&s, &tm);
#endif
    std::array<char, 16> b{};
    std::snprintf(b.data(), b.size(), "%04d%02d%02d%02d%02d%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    return b.data();
}

std::optional<std::array<unsigned char, 4>> ipv4(const std::string& s) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    char tail = 0;
    if (std::sscanf(s.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4 || a > 255 || b > 255 || c > 255 || d > 255) return std::nullopt;
    return std::array<unsigned char, 4>{static_cast<unsigned char>(a), static_cast<unsigned char>(b), static_cast<unsigned char>(c), static_cast<unsigned char>(d)};
}

} // namespace

bool init() {
    static const bool ok = [] {
#ifdef _WIN32
        mbedtls_threading_set_alt(mutexInit, mutexFree, mutexLock, mutexUnlock);
#endif
        return psa_crypto_init() == PSA_SUCCESS;
    }();
    return ok;
}

std::optional<Pem> selfSigned(const std::vector<std::string>& hosts, std::string* error) {
    const auto fail = [&](const char* what, int code) -> std::optional<Pem> {
        if (error) *error = std::string(what) + " failed (" + std::to_string(code) + ")";
        return std::nullopt;
    };
    if (!init()) return fail("Mbed TLS setup", -1);
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context rng;
    mbedtls_pk_context key;
    mbedtls_x509write_cert crt;
    mbedtls_entropy_init(&entropy), mbedtls_ctr_drbg_init(&rng), mbedtls_pk_init(&key), mbedtls_x509write_crt_init(&crt);
    struct Free {
        mbedtls_entropy_context& e;
        mbedtls_ctr_drbg_context& r;
        mbedtls_pk_context& k;
        mbedtls_x509write_cert& c;
        ~Free() { mbedtls_x509write_crt_free(&c), mbedtls_pk_free(&k), mbedtls_ctr_drbg_free(&r), mbedtls_entropy_free(&e); }
    } freeAll{entropy, rng, key, crt};

    static constexpr unsigned char kPers[] = "engine-http-cert";
    if (const int r = mbedtls_ctr_drbg_seed(&rng, mbedtls_entropy_func, &entropy, kPers, sizeof kPers); r) return fail("Random seed", r);
    if (const int r = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)); r) return fail("Key setup", r);
    if (const int r = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), mbedtls_ctr_drbg_random, &rng); r) return fail("Key", r);

    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &key);
    mbedtls_x509write_crt_set_issuer_key(&crt, &key);
    const char* name = "CN=Engine Web Server,O=Engine";
    if (const int r = mbedtls_x509write_crt_set_subject_name(&crt, name); r) return fail("Subject", r);
    if (const int r = mbedtls_x509write_crt_set_issuer_name(&crt, name); r) return fail("Issuer", r);
    std::array<unsigned char, 16> serial{};
    mbedtls_ctr_drbg_random(&rng, serial.data(), serial.size());
    serial[0] = static_cast<unsigned char>((serial[0] & 0x7f) | 0x01); // positive, no leading zero
    if (const int r = mbedtls_x509write_crt_set_serial_raw(&crt, serial.data(), serial.size()); r) return fail("Serial", r);
    const auto now = std::chrono::system_clock::now();
    if (const int r = mbedtls_x509write_crt_set_validity(&crt, stamp(now - std::chrono::hours(24)).c_str(), stamp(now + std::chrono::hours(24 * 730)).c_str()); r)
        return fail("Validity", r);
    if (const int r = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1); r) return fail("Constraints", r);
    if (const int r = mbedtls_x509write_crt_set_key_usage(&crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE | MBEDTLS_X509_KU_KEY_AGREEMENT); r) return fail("Key usage", r);
    mbedtls_asn1_sequence serverAuth{};
    serverAuth.buf = {MBEDTLS_ASN1_OID, MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH), reinterpret_cast<unsigned char*>(const_cast<char*>(MBEDTLS_OID_SERVER_AUTH))};
    if (const int r = mbedtls_x509write_crt_set_ext_key_usage(&crt, &serverAuth); r) return fail("Extended key usage", r);

    // Who it's for: browsers match the address in the link against these.
    std::vector<mbedtls_x509_san_list> sans(hosts.size());
    std::vector<std::array<unsigned char, 4>> ips;
    ips.reserve(hosts.size());
    for (size_t i = 0; i < hosts.size(); ++i) {
        mbedtls_x509_san_list& n = sans[i];
        n = {};
        if (const auto ip = ipv4(hosts[i])) {
            ips.push_back(*ip);
            n.node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
            n.node.san.unstructured_name = {MBEDTLS_ASN1_OCTET_STRING, 4, ips.back().data()};
        } else {
            n.node.type = MBEDTLS_X509_SAN_DNS_NAME;
            n.node.san.unstructured_name = {MBEDTLS_ASN1_IA5_STRING, hosts[i].size(), reinterpret_cast<unsigned char*>(const_cast<char*>(hosts[i].data()))};
        }
        n.next = i + 1 < hosts.size() ? &sans[i + 1] : nullptr;
    }
    if (!sans.empty())
        if (const int r = mbedtls_x509write_crt_set_subject_alternative_name(&crt, sans.data()); r) return fail("Names", r);

    std::array<unsigned char, 4096> buf{};
    Pem out;
    if (const int r = mbedtls_x509write_crt_pem(&crt, buf.data(), buf.size(), mbedtls_ctr_drbg_random, &rng); r) return fail("Certificate", r);
    out.cert = reinterpret_cast<const char*>(buf.data());
    buf.fill(0);
    if (const int r = mbedtls_pk_write_key_pem(&key, buf.data(), buf.size()); r) return fail("Key file", r);
    out.key = reinterpret_cast<const char*>(buf.data());
    return out;
}

#else
bool init() { return false; }
std::optional<Pem> selfSigned(const std::vector<std::string>&, std::string* error) {
    if (error) *error = "This build has no HTTPS (ENGINE_HTTP_TLS off)";
    return std::nullopt;
}
#endif

} // namespace eng::http::tls
