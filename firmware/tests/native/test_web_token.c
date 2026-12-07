/* web_token: HMAC-SHA256 login tokens minted by the manager. The vector
 * below is the cross-check with server/manager (tests/test_device_ops.py,
 * Python's hmac module). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "web_token.h"

#define DEV "cb-0a1b2c"
#define KEY "s3cret-pass"
#define NOW 1800000000LL

int main(void) {
    char tok[WEB_TOKEN_MAX_LEN];
    assert(web_token_make(DEV, KEY, NOW + 3600, tok, sizeof(tok)));
    /* Cross-language vector — server/manager computes the same token. */
    assert(strcmp(tok, "1800003600."
                       "762e5c54cf0c7d746c1d0bcf0df2c82529b8ffbaab9e05f5e45891516f0b4c54") == 0);
    int64_t exp = 0;
    assert(web_token_verify(tok, DEV, KEY, NOW, &exp) && exp == NOW + 3600);

    /* wrong key / device / expired / too far ahead / tampered */
    assert(!web_token_verify(tok, DEV, "other", NOW, NULL));
    assert(!web_token_verify(tok, "cb-ffffff", KEY, NOW, NULL));
    assert(!web_token_verify(tok, DEV, KEY, NOW + 3600, NULL));
    char far[WEB_TOKEN_MAX_LEN];
    assert(web_token_make(DEV, KEY, NOW + WEB_TOKEN_MAX_TTL_S + 10, far, sizeof(far)));
    assert(!web_token_verify(far, DEV, KEY, NOW, NULL));
    char bad[WEB_TOKEN_MAX_LEN];
    strcpy(bad, tok);
    bad[strlen(bad) - 1] ^= 1;
    assert(!web_token_verify(bad, DEV, KEY, NOW, NULL));

    /* malformed */
    assert(!web_token_verify("", DEV, KEY, NOW, NULL));
    assert(!web_token_verify("abc.def", DEV, KEY, NOW, NULL));
    assert(!web_token_verify("1800003600", DEV, KEY, NOW, NULL));
    assert(!web_token_verify("-5.00", DEV, KEY, NOW, NULL));
    assert(!web_token_verify(tok, DEV, "", NOW, NULL));

    printf("%s\n", tok);
    printf("test_web_token: OK\n");
    return 0;
}
