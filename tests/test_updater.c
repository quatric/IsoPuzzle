/* the version compare and the release JSON parser of the self-updater */
#include "updater.h"
#include <stdio.h>
#include <string.h>
static int bad;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                                \
            bad++;                                                                                                     \
        }                                                                                                              \
    } while (0)
int main(void)
{
    CHECK(upd_newer("v1.2.10", "1.2.9"));
    CHECK(upd_newer("1.0.1", "1.0"));
    CHECK(!upd_newer("1.0.0", "1.0"));
    CHECK(!upd_newer("1.0", "1.0.1"));
    CHECK(!upd_newer("v1.0.0", "0.0.0-dev")); /* a dev build is not numeric: never compared */
    CHECK(!upd_newer("latest", "1.0.0"));
    CHECK(!upd_newer("1.0.0", NULL));
    const char *base = "https://github.com/quatric/IsoPuzzle/releases/download/v1.4.0/";
    char json[4000];
    upd_t u;
    snprintf(
        json, sizeof json,
        "{\"url\":\"x\",\"html_url\":\"https://github.com/quatric/IsoPuzzle/releases/tag/v1.4.0\",\"author\":{\"html_url\":\"https://github.com/bot\"},"
        "\"tag_name\":\"v1.4.0\",\"assets\":[{\"name\":\"a\",\"browser_download_url\":\"%sIsoPuzzle-linux-x86_64.tar.gz\"},"
        "{\"browser_download_url\": \"%sSHA256SUMS.txt\"},{\"browser_download_url\":\"%sIsoPuzzle-windows-x86.zip\"},"
        "{\"browser_download_url\":\"https://evil.example/IsoPuzzle-linux-x86_64.tar.gz\"}]}",
        base, base, base);
    CHECK(upd_parse(json, "IsoPuzzle-linux-x86_64.tar.gz", &u));
    CHECK(!strcmp(u.tag, "v1.4.0"));
    CHECK(!strcmp(u.page, "https://github.com/quatric/IsoPuzzle/releases/tag/v1.4.0"));
    CHECK(strstr(u.asset, "github.com/quatric/IsoPuzzle/releases/download/v1.4.0/IsoPuzzle-linux-x86_64.tar.gz") !=
          NULL);
    CHECK(strstr(u.sums, "SHA256SUMS.txt") != NULL);
    CHECK(upd_parse(json, "IsoPuzzle-macos-universal-app.zip", &u) && !u.asset[0]);
    CHECK(!upd_parse("{\"tag_name\":\"latest\"}", "x", &u));    /* rolling tag */
    CHECK(!upd_parse("{\"tag_name\":\"v1.0$(id)\"}", "x", &u)); /* shell metacharacters */
    CHECK(!upd_parse("{\"message\":\"Not Found\"}", "x", &u));
    CHECK(!upd_parse(NULL, "x", &u));
    printf(bad ? "%d failed\n" : "updater tests passed\n", bad);
    return bad != 0;
}
