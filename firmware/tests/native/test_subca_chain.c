/* test_subca_chain.c — tls_enroll_verify_chain(): an enrollment response
 * leaf is accepted from ANY "Chytra Budka Sub-CA*" signed directly by the
 * embedded root, and refused from everything else. PKI comes from
 * gen_subca_pki.sh (openssl CLI) into $PKI_DIR. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "psa/crypto.h"
#include "tls_enroll.h"

static const char *dir;

static void load(mbedtls_x509_crt *crt, const char *name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pem", dir, name);
    /* Read + parse by hand: the firmware path parses NUL-terminated PEM
     * buffers, and parse_file needs MBEDTLS_FS_IO in the host build. */
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        exit(1);
    }
    static unsigned char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    int ret = mbedtls_x509_crt_parse(crt, buf, n + 1);
    if (ret != 0) {
        fprintf(stderr, "parse %s: -0x%04x\n", path, -ret);
        exit(1);
    }
}

/* chain = leaf + intermediates (space-separated names), roots = one name. */
static int verify(const char *leaf, const char *inters, const char *root,
                  const mbedtls_x509_crt **issuer_out, mbedtls_x509_crt *chain) {
    mbedtls_x509_crt roots;
    mbedtls_x509_crt_init(chain);
    mbedtls_x509_crt_init(&roots);
    load(chain, leaf);
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", inters);
    for (char *t = strtok(buf, " "); t; t = strtok(NULL, " ")) load(chain, t);
    load(&roots, root);
    uint32_t flags = 0;
    int ret = tls_enroll_verify_chain(chain, &roots, issuer_out, &flags);
    mbedtls_x509_crt_free(&roots);
    return ret;
}

static void expect_ok(const char *leaf, const char *inters, const char *want_cn) {
    mbedtls_x509_crt chain;
    const mbedtls_x509_crt *issuer = NULL;
    int ret = verify(leaf, inters, "root", &issuer, &chain);
    if (ret != 0 || issuer == NULL) {
        fprintf(stderr, "FAIL %s via [%s]: expected OK, got -0x%04x\n", leaf, inters, -ret);
        exit(1);
    }
    char dn[256];
    mbedtls_x509_dn_gets(dn, sizeof(dn), &issuer->subject);
    if (strstr(dn, want_cn) == NULL) {
        fprintf(stderr, "FAIL %s: issuer %s, want %s\n", leaf, dn, want_cn);
        exit(1);
    }
    printf("ok   %-12s via %-22s issuer=%s\n", leaf, inters, dn);
    mbedtls_x509_crt_free(&chain);
}

static void expect_reject(const char *leaf, const char *inters, const char *root) {
    mbedtls_x509_crt chain;
    const mbedtls_x509_crt *issuer = (const mbedtls_x509_crt *)1;
    int ret = verify(leaf, inters, root, &issuer, &chain);
    if (ret == 0 || issuer != NULL) {
        fprintf(stderr, "FAIL %s via [%s] / %s: expected REJECT\n", leaf, inters, root);
        exit(1);
    }
    printf("ok   %-12s via %-22s rejected (-0x%04x)\n", leaf, inters, -ret);
    mbedtls_x509_crt_free(&chain);
}

int main(void) {
    dir = getenv("PKI_DIR");
    if (!dir) {
        fprintf(stderr, "PKI_DIR not set\n");
        return 1;
    }
    if (psa_crypto_init() != PSA_SUCCESS) {  /* mbedtls 4: pk parsing needs PSA */
        fprintf(stderr, "psa_crypto_init failed\n");
        return 1;
    }
    /* Accepted: the primary sub-CA and a per-network one, also with the
     * embedded primary appended after the response's own intermediate. */
    expect_ok("leaf_main", "sub_main", "Chytra Budka Sub-CA");
    expect_ok("leaf_grg", "sub_grg", "Chytra Budka Sub-CA garage");
    expect_ok("leaf_grg", "sub_grg sub_main", "Chytra Budka Sub-CA garage");
    /* Bare leaf from the manager: only the embedded primary (appended by
     * the firmware) is there, after an unrelated intermediate. */
    expect_ok("leaf_main", "sub_grg sub_main", "Chytra Budka Sub-CA");

    /* Refused. */
    expect_reject("leaf_grg", "sub_main", "root");          /* no path */
    expect_reject("leaf_other", "sub_other", "root");       /* other branch */
    expect_reject("leaf_sneaky", "sub_sneaky", "root");     /* CN in O= value */
    expect_reject("leaf_root", "", "root");                 /* root signed leaf */
    expect_reject("leaf_deep", "sub_deep mid", "root");     /* too deep */
    expect_reject("leaf_evil", "sub_evil", "root");         /* foreign root */
    expect_reject("leaf_grg", "sub_grg", "evilroot");       /* wrong anchor */

    printf("test_subca_chain: all passed\n");
    return 0;
}
