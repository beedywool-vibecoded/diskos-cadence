/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host tests for cadence_proto.c: protocol parsing, the manifest diff, the play queue file. */
#include "cadence_proto.h"
#include "dispname.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static int fails, checks;
#define CHECK(c) do{ checks++; if(!(c)){ fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } }while(0)
#define STREQ(a,b) do{ checks++; if(strcmp((a),(b))){ fails++; fprintf(stderr, "FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b)); } }while(0)
#define S(x) x, strlen(x)

static void t_json(void){
    const char *js = "{ \"a\" : 1, \"nested\": {\"a\": 2, \"s\": \"x}\\\"y\"}, \"s\":\"h\\u00e9\\ud83c\\udfb5\\n\", \"big\": 1796467300000, \"f\": 233.4, \"t\": true, \"arr\": [1, \"two\", {\"x\":[3]}], \"n\": null }";
    char b[64];
    CHECK(cad_json_int(S(js), "a", 0) == 1);
    CHECK(cad_json_str(S(js), "s", b, sizeof b)); STREQ(b, "h\xc3\xa9\xf0\x9f\x8e\xb5\n");
    CHECK(cad_json_int(S(js), "big", 0) == 1796467300000LL);
    CHECK(cad_json_num(S(js), "f", 0) > 233.39 && cad_json_num(S(js), "f", 0) < 233.41);
    CHECK(cad_json_bool(S(js), "t", 0) == 1);
    CHECK(cad_json_int(S(js), "missing", -7) == -7);
    cad_span v;
    CHECK(cad_json_find(S(js), "nested", &v) && v.p[0] == '{');
    CHECK(cad_json_int(v.p, v.n, "a", 0) == 2);
    CHECK(cad_json_str(v.p, v.n, "s", b, sizeof b)); STREQ(b, "x}\"y");
    CHECK(cad_json_find(S(js), "arr", &v));
    CHECK(cad_json_array(v, NULL, NULL) == 3);
    CHECK(cad_json_find(S(js), "n", &v) && cad_json_is_null(v));
    /* cut on a character boundary */
    char small[4];
    CHECK(cad_json_str(S("{\"s\":\"a\\u00e9\\u00e9\"}"), "s", small, sizeof small)); STREQ(small, "a\xc3\xa9");
    char q[64];
    CHECK(cad_json_quote(q, sizeof q, "a\"b\\c\n\x01") > 0); STREQ(q, "\"a\\\"b\\\\c\\n\\u0001\"");
    CHECK(cad_json_quote(q, 4, "abcdef") == -1);
    /* malformed input never crashes */
    CHECK(!cad_json_find(S("{\"a\":"), "a", &v));
    CHECK(!cad_json_find(S("[1,2]"), "a", &v));
    CHECK(cad_json_int(S("{\"a\":\"5\"}"), "a", 9) == 9);
}

static void t_answers(void){
    const char *hello = "{\"api\":1,\"minClient\":1,\"now\":1796467300000,\"server\":{\"name\":\"Cadence\",\"revision\":\"a1b2c3d\"},"
        "\"device\":{\"id\":7,\"name\":\"Snowsky Disc\",\"icon\":\"album\"},\"account\":{\"name\":\"Beedy\",\"hash\":\"3f9a1c0e\"},"
        "\"settings\":{\"sync\":{\"folder\":\"Music/Cadence\",\"liked\":true,\"playlists\":[\"pl:Qw3rTy\",\"smart:Zx81\"],\"everything\":false,\"picks\":[],\"capBytes\":64000000000},"
        "\"remote\":{\"enabled\":true,\"volumeMax\":90,\"allowPlay\":true},\"discord\":{\"show\":true}},"
        "\"libraryCursor\":\"v1.48213\",\"manifestEtag\":\"\\\"m-9c1e\\\"\",\"rotate\":false,\"discordLinked\":true,\"limits\":{\"playsBatch\":100,\"pageMax\":500}}";
    cad_hello h;
    CHECK(cad_parse_hello(S(hello), &h));
    CHECK(h.api == 1 && h.min_client == 1 && h.device_id == 7);
    STREQ(h.device_name, "Snowsky Disc"); STREQ(h.account_hash, "3f9a1c0e"); STREQ(h.library_cursor, "v1.48213");
    STREQ(h.manifest_etag, "\"m-9c1e\"");
    CHECK(h.remote_volume_max == 90 && h.discord_show && h.discord_linked && h.sync_liked && !h.sync_everything);
    CHECK(h.sync_playlists == 2 && h.sync_picks == 0 && h.sync_cap_bytes == 64000000000LL);
    STREQ(h.sync_folder, "Music/Cadence"); STREQ(h.device_icon, "album");
    CHECK(!cad_parse_hello(S("{\"detail\":\"x\"}"), &h));
    cad_link_start ls;
    CHECK(cad_parse_link_start(S("{\"deviceCode\":\"Gx7abc\",\"userCode\":\"K7QM-4XPD\",\"verifyUrl\":\"https://c.example/link-disc?code=K7QM4XPD\",\"expiresIn\":600,\"interval\":5,\"now\":1}"), &ls));
    STREQ(ls.user_code, "K7QM-4XPD"); CHECK(ls.interval == 5 && ls.expires_in == 600);
    cad_link_ok ok;
    CHECK(cad_parse_link_ok(S("{\"token\":\"ld_q3V\",\"device\":{\"id\":7,\"name\":\"Snowsky Disc\"},\"account\":{\"name\":\"Beedy\",\"hash\":\"3f9a1c0e\"},\"now\":2}"), &ok));
    STREQ(ok.token, "ld_q3V"); CHECK(ok.device_id == 7);
    cad_hello h2;
    const char *hj = "{\"api\":1,\"minClient\":1,\"now\":5,\"device\":{\"id\":7,\"name\":\"Disc\"},\"account\":{\"name\":\"B\",\"hash\":\"3f9a1c0e\"},"
                     "\"settings\":{\"sync\":{\"mode\":\"picks\",\"liked\":true,\"playlists\":[\"pl:a\"],\"picks\":[\"al:7d1f03bb\",\"added:X\"],\"capBytes\":0,\"keepFreeBytes\":1000,\"chargingOnly\":true},"
                     "\"remote\":{\"enabled\":false,\"volumeMax\":90},\"discord\":{\"show\":true}},\"libraryCursor\":\"v1.4\",\"manifestEtag\":\"\\\"m-1\\\"\",\"rotate\":true,\"discordLinked\":true}";
    CHECK(cad_parse_hello(S(hj), &h2));
    STREQ(h2.sync_mode, "picks"); CHECK(h2.sync_picks == 2 && h2.sync_playlists == 1 && h2.sync_charging_only && !h2.remote_enabled);
    CHECK(h2.remote_volume_max == 90 && h2.discord_show && h2.rotate && h2.device_id == 7 && h2.sync_keep_free == 1000);
    STREQ(h2.manifest_etag, "\"m-1\""); CHECK(h2.sync_picks_v.n > 0);
    STREQ(h2.sync_folder, "Cadence");   /* no folder: the default */
    CHECK(!cad_parse_link_ok(S("{\"token\":\"bad token\\r\\nX: y\"}"), &ok));   /* header injection refused */
    char code[32], detail[64];
    cad_parse_error(S("{\"detail\":\"This song is no longer on Google Drive.\",\"code\":\"song_gone\"}"), code, sizeof code, detail, sizeof detail);
    STREQ(code, "song_gone"); STREQ(detail, "This song is no longer on Google Drive.");
}

typedef struct { int n, truncated; char last[256]; } lines_ctx;
static int on_line(void *ctx, char *line, size_t n, int truncated){
    lines_ctx *c = ctx;
    c->n++; c->truncated += truncated;
    snprintf(c->last, sizeof c->last, "%.*s", (int)n, line);
    return 0;
}
static int cnt_songs(void *ctx, cad_span el, int i){ (void)i; (void)el; (*(int *)ctx)++; return 1; }
static void t_records(void){
    cad_rec r;
    const char *song = "{\"t\":\"song\",\"seq\":48001,\"key\":\"added:Xk2mP0a9QeLw\",\"title\":\"Kessoku\",\"artist\":\"Kessoku Band\",\"albumArtist\":\"Kessoku Band\",\"album\":\"Kessoku Band\",\"albumKey\":\"al:7d1f\",\"track\":3,\"disc\":1,\"year\":2022,\"genre\":\"Rock\",\"dur\":233.4,\"size\":9338210,\"fmt\":\"flac\",\"rate\":44100,\"bits\":16,\"ch\":2,\"art\":\"h:9f2c\",\"liked\":true,\"added\":1790000000000,\"plays\":12,\"probed\":true}";
    CHECK(cad_parse_record(S(song), &r) && r.t == CR_SONG);
    CHECK(r.seq == 48001 && r.track == 3 && r.liked && r.size == 9338210 && r.plays == 12);
    STREQ(r.key, "added:Xk2mP0a9QeLw"); STREQ(r.album_key, "al:7d1f"); STREQ(r.art, "h:9f2c");
    const char *pl = "{\"t\":\"playlist\",\"seq\":48005,\"key\":\"pl:Qw3rTy\",\"name\":\"Road\",\"count\":2,\"updated\":1796400000000,\"art\":null,\"keep\":true,\"songs\":[\"added:Xk2mP0a9QeLw\",\"navidrome:4f2a\"]}";
    CHECK(cad_parse_record(S(pl), &r) && r.t == CR_PLAYLIST && r.keep);
    int n = 0; CHECK(cad_json_array(r.songs, cnt_songs, &n) == 2 && n == 2);
    CHECK(r.art[0] == 0);
    CHECK(cad_parse_record(S("{\"t\":\"del\",\"seq\":48007,\"kind\":\"song\",\"key\":\"telegram:88123\"}"), &r) && r.t == CR_DEL);
    STREQ(r.kind, "song");
    CHECK(cad_parse_record(S("{\"t\":\"page\",\"cursor\":\"v1.48007\",\"more\":false,\"total\":3120,\"now\":1796467300000}"), &r) && r.t == CR_PAGE);
    STREQ(r.cursor, "v1.48007"); CHECK(!r.more && r.total == 3120);
    CHECK(cad_parse_record(S("{\"t\":\"future\",\"x\":1}"), &r) && r.t == CR_UNKNOWN);
    const char *file = "{\"t\":\"file\",\"key\":\"added:X\",\"rev\":\"r-5e1d0a\",\"path\":\"Cadence/Kessoku Band/Kessoku Band/03 Kessoku.flac\",\"fmt\":\"flac\",\"size\":9338210,\"sizeExact\":true,\"sha256\":\"b194\",\"dur\":233.4,\"cover\":null,\"why\":[\"liked\"]}";
    CHECK(cad_parse_record(S(file), &r) && r.t == CR_FILE && r.size_exact);
    STREQ(r.rev, "r-5e1d0a"); STREQ(r.path, "Cadence/Kessoku Band/Kessoku Band/03 Kessoku.flac");
    /* linked-devices.md protocol 1 rev 2: likedAt, artistKey, playlist rev, list items, the manifest's mode */
    CHECK(cad_parse_record(S("{\"t\":\"song\",\"key\":\"added:Y\",\"artistKey\":\"ar:51c2a9e0\",\"liked\":true,\"likedAt\":1790000000000}"), &r));
    STREQ(r.artist_key, "ar:51c2a9e0"); CHECK(r.liked_at == 1790000000000LL);
    CHECK(cad_parse_record(S("{\"t\":\"playlist\",\"seq\":5,\"key\":\"pl:Qw3rTy\",\"name\":\"Road\",\"count\":42,\"rev\":\"p-1c9e2a\"}"), &r) && r.t == CR_PLAYLIST);
    STREQ(r.rev, "p-1c9e2a");
    CHECK(cad_parse_record(S("{\"t\":\"item\",\"key\":\"navidrome:4f2a\"}"), &r) && r.t == CR_ITEM);
    STREQ(r.key, "navidrome:4f2a");
    CHECK(cad_parse_record(S("{\"t\":\"head\",\"etag\":\"\\\"m-9c\\\"\",\"mode\":\"off\",\"count\":0}"), &r) && r.t == CR_HEAD);
    STREQ(r.mode, "off"); STREQ(r.etag, "\"m-9c\"");

    /* line splitting, with an over-long line dropped */
    cad_lines l; lines_ctx c = {0};
    CHECK(cad_lines_init(&l, 32, on_line, &c) == 0);
    const char *stream = "{\"a\":1}\r\n{\"b\":2}\n";
    for(size_t i = 0; i < strlen(stream); i++) cad_lines_feed(&l, stream + i, 1);   /* byte by byte */
    CHECK(c.n == 2); STREQ(c.last, "{\"b\":2}");
    cad_lines_feed(&l, S("0123456789012345678901234567890123456789\nshort"));
    CHECK(c.n == 3 && c.truncated == 1);
    cad_lines_end(&l);
    CHECK(c.n == 4); STREQ(c.last, "short");
    cad_lines_free(&l);
}

typedef struct { int n; char ev[48]; char data[2048]; } sse_ctx;
static int on_event(void *ctx, const char *ev, const char *d, size_t n){
    sse_ctx *c = ctx; c->n++;
    snprintf(c->ev, sizeof c->ev, "%s", ev); snprintf(c->data, sizeof c->data, "%.*s", (int)n, d);
    return 0;
}
static void t_sse(void){
    cad_sse s; sse_ctx c = {0};
    CHECK(cad_sse_init(&s, 4096, on_event, &c) == 0);
    cad_sse_feed(&s, S(": ping\n\nretry: 1000\n\nevent: command\ndata: {\"kind\":\"pause\",\n"));
    CHECK(c.n == 0);
    cad_sse_feed(&s, S("data: \"id\":\"c1\"}\r\n\r\n"));
    CHECK(c.n == 1); STREQ(c.ev, "command"); STREQ(c.data, "{\"kind\":\"pause\",\n\"id\":\"c1\"}");
    cad_sse_feed(&s, S("data: {\"now\":5}\n\n"));
    CHECK(c.n == 2); STREQ(c.ev, "message");
    /* a data line longer than the line buffer */
    char big[3000]; memset(big, 'x', sizeof big); big[0] = '"'; big[sizeof big - 1] = 0;
    cad_sse_feed(&s, S("event: hello\ndata: "));
    cad_sse_feed(&s, big, strlen(big));
    cad_sse_feed(&s, S("\n\n"));
    CHECK(c.n == 3); STREQ(c.ev, "hello"); CHECK(strlen(c.data) == 2047 || strlen(c.data) == strlen(big));
    /* over the data cap: dropped, the stream goes on */
    char huge[5000]; memset(huge, 'y', sizeof huge); huge[sizeof huge - 1] = 0;
    cad_sse_feed(&s, S("data: ")); cad_sse_feed(&s, huge, strlen(huge)); cad_sse_feed(&s, S("\n\n"));
    CHECK(c.n == 3);
    cad_sse_feed(&s, S("event: sync\ndata: {}\n\n"));
    CHECK(c.n == 4); STREQ(c.ev, "sync");
    cad_sse_free(&s);
}

static void t_commands(void){
    char keys[CAD_QUEUE_MAX][CAD_KEY_MAX];
    cad_cmd c; c.keys = keys;
    CHECK(cad_parse_command(S("{\"now\":1,\"id\":\"c9\",\"kind\":\"seek\",\"position\":81.5,\"by\":\"tab\"}"), &c));
    CHECK(c.kind == CC_SEEK && c.position > 81.4); STREQ(c.id, "c9");
    CHECK(cad_parse_command(S("{\"kind\":\"volume\",\"step\":4}"), &c) && c.kind == CC_VOLUME && !c.has_level && c.step == 4);
    CHECK(cad_parse_command(S("{\"kind\":\"volume\",\"level\":64}"), &c) && c.has_level && c.level == 64);
    const char *play = "{\"kind\":\"play\",\"id\":\"c2\",\"state\":{\"queue\":["
        "{\"id\":\"mine\",\"source\":\"device\",\"title\":\"x\"},"
        "{\"id\":\"Xk2m\",\"source\":\"added\",\"title\":\"Kessoku\"},"
        "{\"id\":\"4f2a\",\"source\":\"navidrome\"},"
        "{\"id\":\"t1\",\"source\":\"added\",\"together\":{}}],"
        "\"index\":2,\"position\":12.5,\"playing\":true}}";
    CHECK(cad_parse_command(S(play), &c) && c.kind == CC_PLAY);
    CHECK(c.nkeys == 2); STREQ(keys[0], "added:Xk2m"); STREQ(keys[1], "navidrome:4f2a");
    CHECK(c.index == 1 && c.position > 12.4 && c.playing);
    CHECK(cad_parse_command(S("{\"kind\":\"playSong\",\"key\":\"added:Xk2m\",\"position\":3}"), &c) && c.nkeys == 1);
    CHECK(cad_parse_command(S("{\"kind\":\"queue\",\"keys\":[\"a:1\",\"b:2\",\"bad\"],\"mode\":\"next\"}"), &c) && c.nkeys == 2 && !c.queue_end);
    CHECK(cad_parse_command(S("{\"kind\":\"playList\",\"list\":\"pl:Qw3rTy\",\"shuffle\":true}"), &c) && c.shuffle);
    STREQ(c.list, "pl:Qw3rTy");
    CHECK(!cad_parse_command(S("{\"kind\":\"selfDestruct\"}"), &c));
    char key[64];
    CHECK(!cad_item_key(S("{\"id\":\"x\",\"source\":\"local\"}"), key, sizeof key));
}

static char got[64]; static size_t gl;
static int out_cb(void *ctx, const char *p, size_t n){ (void)ctx; memcpy(got + gl, p, n); gl += n; got[gl] = 0; return 0; }
static void t_http(void){
    cad_url u;
    CHECK(cad_url_parse("cadence.example", &u) && u.https && u.port == 443 && !strcmp(u.host, "cadence.example") && !u.prefix[0]);
    CHECK(cad_url_parse("http://192.168.1.5:3000/", &u) && !u.https && u.port == 3000 && !u.prefix[0]);
    CHECK(cad_url_parse("HTTPS://Music.Example.com:8443/cadence/", &u) && u.port == 8443 && !strcmp(u.host, "music.example.com") && !strcmp(u.prefix, "/cadence"));
    CHECK(cad_url_parse("http://[::1]:8080", &u) && !strcmp(u.host, "::1") && u.port == 8080);
    CHECK(!cad_url_parse("ftp://x", &u));
    CHECK(!cad_url_parse("http://bad host", &u));
    CHECK(!cad_url_parse("http://x:99999", &u));
    CHECK(!cad_url_parse("", &u));
    char out[128];
    cad_url_parse("http://127.0.0.1:8099/x", &u); cad_url_format(&u, out, sizeof out); STREQ(out, "http://127.0.0.1:8099/x");
    cad_url_parse("cadence.example", &u); cad_url_format(&u, out, sizeof out); STREQ(out, "https://cadence.example");
    CHECK(cad_host_is_private("192.168.1.5") && cad_host_is_private("10.0.0.1") && cad_host_is_private("172.20.1.1"));
    CHECK(cad_host_is_private("127.0.0.1") && cad_host_is_private("localhost") && cad_host_is_private("nas.local"));
    CHECK(!cad_host_is_private("8.8.8.8") && !cad_host_is_private("172.32.0.1") && !cad_host_is_private("cadence.example"));
    CHECK(cad_urlenc("added:Xk2/m p", out, sizeof out) > 0); STREQ(out, "added%3AXk2%2Fm%20p");

    const char *head = "HTTP/1.1 206 Partial Content\r\nContent-Length: 100\r\ncontent-range: bytes 100-199/1000\r\n"
                       "ETag: \"abc\"\r\nRepr-Digest: sha-256=:47DEQpj8HBSa+/TImW+5JCeuQeRkm5NMpJWZG3hSuFU=:\r\nRetry-After: 2\r\n"
                       "X-Cadence-Rev: r-1\r\nDate: Sun, 06 Dec 2026 10:00:00 GMT\r\nConnection: close\r\n\r\n";
    cad_resp r;
    CHECK(cad_http_parse_head(S(head), &r) && r.status == 206 && r.content_length == 100 && r.range_start == 100 && r.range_total == 1000);
    STREQ(r.etag, "\"abc\""); STREQ(r.x_rev, "r-1"); CHECK(r.retry_after == 2 && !r.keep_alive);
    unsigned char dg[32]; char hex[65];
    CHECK(cad_repr_digest_sha256(r.repr_digest, dg)); cad_hex(dg, 32, hex);
    STREQ(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");   /* sha-256 of nothing */
    CHECK(cad_http_date_ms(r.date) == 1796551200000LL);
    CHECK(cad_http_date_ms("garbage") == -1);
    CHECK(!cad_http_parse_head(S("SSH-2.0\r\n\r\n"), &r));
    /* 429: Retry-After as an HTTP date, against the answer's Date */
    const char *h429 = "HTTP/1.1 429 Too Many Requests\r\nRetry-After: Sun, 06 Dec 2026 10:01:30 GMT\r\n"
                       "Date: Sun, 06 Dec 2026 10:00:00 GMT\r\nContent-Length: 0\r\n\r\n";
    CHECK(cad_http_parse_head(S(h429), &r) && r.status == 429 && r.retry_after == 90);
    const char *h429b = "HTTP/1.1 429 Too Many Requests\r\nRetry-After: Sun, 06 Dec 2026 09:59:00 GMT\r\n"
                        "Date: Sun, 06 Dec 2026 10:00:00 GMT\r\nContent-Length: 0\r\n\r\n";
    CHECK(cad_http_parse_head(S(h429b), &r) && r.retry_after == 1);   /* a date already past: at least a second */

    /* chunked, fed in odd pieces */
    const char *ch = "4\r\nWiki\r\n5;ext=1\r\npedia\r\nE\r\n in\r\n\r\nchunks.\r\n0\r\nTrailer: x\r\n\r\n";
    cad_chunked c; memset(&c, 0, sizeof c);
    for(size_t i = 0; i < strlen(ch); i += 3){ size_t k = strlen(ch) - i < 3 ? strlen(ch) - i : 3; CHECK(cad_chunked_feed(&c, ch + i, k, out_cb, NULL) == 0); }
    CHECK(c.done); STREQ(got, "Wikipedia in\r\n\r\nchunks.");
    memset(&c, 0, sizeof c);
    CHECK(cad_chunked_feed(&c, S("zz\r\n"), NULL, NULL) < 0);
}

static void t_paths(void){
    CHECK(cad_path_ok("Cadence/Kessoku Band/Kessoku Band/03 Kessoku.flac"));
    CHECK(cad_path_ok("Cadence/_Singles/Artist - Song.mp3"));
    CHECK(!cad_path_ok("Music/x.mp3"));
    CHECK(!cad_path_ok("/Cadence/x.mp3"));
    CHECK(!cad_path_ok("Cadence/../etc/passwd"));
    CHECK(!cad_path_ok("Cadence/a/../../x"));
    CHECK(!cad_path_ok("Cadence/.cadence/index.tsv"));
    CHECK(!cad_path_ok("Cadence//x.mp3"));
    CHECK(!cad_path_ok("Cadence/a:b.mp3"));
    CHECK(!cad_path_ok("Cadence/a\\b.mp3"));
    CHECK(!cad_path_ok("Cadence/trailing. /x.mp3"));
    CHECK(!cad_path_ok("Cadence/dir/"));
    char longc[120]; memset(longc, 'a', sizeof longc); longc[sizeof longc - 1] = 0;
    char p[200]; snprintf(p, sizeof p, "Cadence/%s.mp3", longc);
    CHECK(!cad_path_ok(p));
    /* sync.folder (linked-devices.md 6.1, 6.2): 1 to 3 parts, paths under it only */
    CHECK(cad_folder_ok("Cadence") && cad_folder_ok("Music/Cadence") && cad_folder_ok("a/b/c"));
    CHECK(!cad_folder_ok("a/b/c/d") && !cad_folder_ok("") && !cad_folder_ok(".diskos") && !cad_folder_ok("../x") && !cad_folder_ok("/abs"));
    CHECK(cad_path_in("Music/Cadence/A/B/01 x.flac", "Music/Cadence"));
    CHECK(!cad_path_in("Music/Other/x.flac", "Music/Cadence") && !cad_path_in("Music/Cadence", "Music/Cadence"));
    CHECK(!cad_path_in("Music/CadenceX/x.flac", "Music/Cadence") && !cad_path_in("Music/Cadence/../x.flac", "Music/Cadence"));
    CHECK(cad_path_safe("Old/A/x.mp3") && !cad_path_safe("Old/../x.mp3") && !cad_path_safe(""));
}

static int64_t fake_size(void *ctx, const char *path){
    (void)ctx;
    if(strstr(path, "missing")) return -1;
    if(strstr(path, "changed")) return 1;
    return 100;
}
static void t_index_diff(void){
    char dir[] = "/tmp/cadence_test_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char file[256]; snprintf(file, sizeof file, "%s/index.tsv", dir);
    cad_index ix;
    CHECK(cad_index_load(&ix, file) == 0 && ix.n == 0);
    snprintf(ix.server, sizeof ix.server, "cadence.example"); snprintf(ix.account, sizeof ix.account, "3f9a1c0e");
    const char *keys[] = { "a:keep", "a:newrev", "a:gone", "a:missing", "a:moved", "a:kept_source", "a:changed" };
    const char *paths[] = { "Cadence/keep.mp3", "Cadence/newrev.mp3", "Cadence/gone.mp3", "Cadence/missing.mp3", "Cadence/old.mp3", "Cadence/src.mp3", "Cadence/changed.mp3" };
    for(int i = 0; i < 7; i++){
        cad_idx_ent e; memset(&e, 0, sizeof e);
        snprintf(e.key, sizeof e.key, "%s", keys[i]); snprintf(e.rev, sizeof e.rev, "r1");
        snprintf(e.path, sizeof e.path, "%s", paths[i]); e.size = 100; e.written = 1;
        CHECK(cad_index_put(&ix, &e) == 0);
    }
    CHECK(cad_index_save(&ix, file) == 0);
    cad_index_free(&ix);
    CHECK(cad_index_load(&ix, file) == 1 && ix.n == 7);
    STREQ(ix.account, "3f9a1c0e"); STREQ(ix.server, "cadence.example");
    CHECK(cad_index_find_path(&ix, "Cadence/gone.mp3") == 2 && cad_index_find_key(&ix, "a:moved") == 4);

    cad_mfile f[6]; memset(f, 0, sizeof f);
    const char *mk[] = { "a:keep", "a:newrev", "a:missing", "a:moved", "a:new", "a:changed" };
    const char *mp[] = { "Cadence/keep.mp3", "Cadence/newrev.mp3", "Cadence/missing.mp3", "Cadence/new_place.mp3", "Cadence/new.mp3", "Cadence/changed.mp3" };
    for(int i = 0; i < 6; i++){
        snprintf(f[i].key, sizeof f[i].key, "%s", mk[i]); snprintf(f[i].path, sizeof f[i].path, "%s", mp[i]);
        snprintf(f[i].rev, sizeof f[i].rev, "%s", i == 1 ? "r2" : "r1"); f[i].size = 1000;
    }
    const char *keep[] = { "a:kept_source" };
    cad_diff d;
    CHECK(cad_manifest_diff(&ix, f, 6, keep, 1, 1, fake_size, NULL, &d) == 0);
    /* add: newrev (rev), missing (file gone), new, changed (size differs) in manifest order */
    CHECK(d.nadd == 4 && d.add[0] == 1 && d.add[1] == 2 && d.add[2] == 4 && d.add[3] == 5);
    CHECK(d.nmove == 1 && d.move[0] == 3);
    CHECK(d.keep == 1);
    CHECK(d.nremove == 1 && d.remove[0] == 2);   /* gone; kept_source stays */
    CHECK(d.add_bytes == 4000 && d.remove_bytes == 100);
    CHECK(cad_diff_fit(&d, f, 2100) == 2 && d.nadd == 2);
    cad_diff_free(&d);
    /* incomplete manifest: nothing removed */
    CHECK(cad_manifest_diff(&ix, f, 6, NULL, 0, 0, fake_size, NULL, &d) == 0 && d.nremove == 0);
    cad_diff_free(&d);
    /* an index with a bad path line is refused line by line */
    FILE *fp = fopen(file, "a"); fputs("a:evil\tr1\t../../etc/x\t1\t1\n", fp); fputs("a:torn\tr1\tCadence/t.mp3", fp); fclose(fp);
    cad_index_free(&ix);
    CHECK(cad_index_load(&ix, file) == 1 && ix.n == 7);
    /* the journal: a write and a delete survive a reload, and a save folds them in */
    cad_idx_ent j; memset(&j, 0, sizeof j);
    snprintf(j.key, sizeof j.key, "a:journal"); snprintf(j.rev, sizeof j.rev, "r9"); snprintf(j.path, sizeof j.path, "Cadence/j.mp3"); j.size = 5;
    CHECK(cad_index_journal(file, &j, 0) == 0);
    snprintf(j.key, sizeof j.key, "a:keep");
    CHECK(cad_index_journal(file, &j, 1) == 0);
    cad_index_free(&ix);
    CHECK(cad_index_load(&ix, file) == 1 && cad_index_replay(&ix, file) == 2);
    CHECK(ix.n == 7 && cad_index_find_key(&ix, "a:journal") >= 0 && cad_index_find_key(&ix, "a:keep") < 0);
    CHECK(cad_index_save(&ix, file) == 0);
    char jf[300]; snprintf(jf, sizeof jf, "%s.log", file);
    CHECK(access(jf, F_OK) != 0);
    cad_index_free(&ix);
    unlink(file); rmdir(dir);
}

static void t_plays(void){
    char dir[] = "/tmp/cadence_test_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char file[256]; snprintf(file, sizeof file, "%s/plays.jsonl", dir);
    cad_play p; memset(&p, 0, sizeof p);
    snprintf(p.id, sizeof p.id, "d7-4b1e9a-000001"); snprintf(p.key, sizeof p.key, "added:Xk2m");
    snprintf(p.title, sizeof p.title, "Kes\"soku"); snprintf(p.artist, sizeof p.artist, "Kessoku Band"); snprintf(p.album, sizeof p.album, "KB");
    snprintf(p.end, sizeof p.end, "finished"); snprintf(p.via, sizeof p.via, "storage"); snprintf(p.clock, sizeof p.clock, "server");
    p.at = 1796460000000LL; p.listened = 228.7; p.length = 233.4; p.mono = 12345;
    char line[2048];
    int n = cad_play_json(&p, line, sizeof line);
    CHECK(n > 0 && strstr(line, "\"source\":\"added\"") && strstr(line, "\"id\":\"Xk2m\"") && strstr(line, "Kes\\\"soku"));
    cad_play q;
    CHECK(cad_play_parse(line, (size_t)n, &q)); STREQ(q.title, "Kes\"soku"); CHECK(q.at == p.at && q.listened > 228.6);
    for(int i = 0; i < 5; i++){ snprintf(p.id, sizeof p.id, "d7-4b1e9a-%06d", i); CHECK(cad_queue_append(file, &p) == 0); }
    CHECK(cad_queue_count(file) == 5);
    FILE *f = fopen(file, "a"); fputs("{\"id\":\"torn", f); fclose(f);   /* a power cut mid-line */
    cad_play got[3]; int used;
    CHECK(cad_queue_peek(file, got, 3, &used) == 3 && used == 3);
    STREQ(got[2].id, "d7-4b1e9a-000002");
    CHECK(cad_queue_pop(file, used) == 0);
    CHECK(cad_queue_peek(file, got, 3, &used) == 2 && used == 2);   /* the torn tail is not a play */
    STREQ(got[0].id, "d7-4b1e9a-000003");
    char body[8192];
    CHECK(cad_plays_body(got, 2, body, sizeof body) > 0 && !strncmp(body, "{\"plays\":[{", 11));
    CHECK(cad_plays_body(got, 2, body, 40) == -1);
    for(int i = 0; i < 10; i++) cad_queue_append(file, &p);
    CHECK(cad_queue_trim(file, 4) > 0 && cad_queue_count(file) == 4);
    unlink(file); rmdir(dir);

    char key[128];
    cad_local_key("  Kessoku  Band ", "Kessoku|Band", "Guitar, Loneliness", key, sizeof key);
    STREQ(key, "local:kessoku band|kessokuband|guitar, loneliness");
    CHECK(!cad_play_counts(20, 25));
    CHECK(cad_play_counts(120, 233) && !cad_play_counts(100, 233));
    CHECK(cad_play_counts(240, 600) && !cad_play_counts(239, 600));
}

static void t_clock_state(void){
    cad_clock c; memset(&c, 0, sizeof c);
    int64_t off;
    CHECK(!cad_clock_offset(&c, &off));
    cad_clock_sample(&c, 1000500, 1000, 2000);        /* rtt 1000 -> offset 1000500 - 1500 */
    cad_clock_sample(&c, 2000100, 1000000, 1000100);  /* rtt 100, the better sample */
    cad_clock_sample(&c, 5, 0, 5000);                 /* rtt too long: ignored */
    CHECK(cad_clock_offset(&c, &off) && off == 2000100 - 1000050);
    for(int i = 0; i < 20; i++){ int64_t b = cad_backoff_ms(i, 2000, 300000, 0.999); CHECK(b >= 0 && b <= 300000); }
    CHECK(cad_backoff_ms(0, 2000, 300000, 0.5) == 1000);

    cad_qitem q[2]; memset(q, 0, sizeof q);
    snprintf(q[0].key, sizeof q[0].key, "added:Xk2m"); snprintf(q[0].title, sizeof q[0].title, "Kessoku"); q[0].duration = 233.4;
    snprintf(q[0].art, sizeof q[0].art, "/api/songs/art/9f2c");
    snprintf(q[1].key, sizeof q[1].key, "local:a|b|c"); snprintf(q[1].title, sizeof q[1].title, "My rip");
    cad_state s; memset(&s, 0, sizeof s);
    s.have = 1; s.n = 2; s.queue = q; s.index = 1; s.position = 81.5; s.playing = 1; s.volume = 64; s.battery = 78;
    s.device_id = "device-7"; s.device_name = "Snowsky Disc"; s.sync_state = "idle";
    char out[4096];
    CHECK(cad_state_json(&s, out, sizeof out) > 0);
    CHECK(strstr(out, "{\"id\":\"Xk2m\",\"source\":\"added\"") != NULL);
    CHECK(strstr(out, "\"source\":\"device\"") && strstr(out, "\"id\":\"device-7:local:a|b|c\""));
    CHECK(strstr(out, ",\"device\":{\"volume\":64") != NULL && !strstr(out, "\"disc\""));
    snprintf(q[1].cover_hash, sizeof q[1].cover_hash, "abc123");
    CHECK(cad_state_json(&s, out, sizeof out) > 0 && strstr(out, "\"coverHash\":\"abc123\""));
    CHECK(strstr(out, "\"index\":1,\"position\":81.5,\"playing\":true") != NULL);
    s.have = 0;
    CHECK(cad_state_json(&s, out, sizeof out) > 0 && !strncmp(out, "{\"state\":null,", 14));
}


static void t_dispname(void){
    char b[64];
    dn_copy(b, sizeof b, "01 Song.mp3"); STREQ(b, "01 Song");
    dn_copy(b, sizeof b, "Track.FLAC"); STREQ(b, "Track");
    dn_copy(b, sizeof b, "a.b.c.opus"); STREQ(b, "a.b.c");
    dn_copy(b, sizeof b, "Mr. Brightside"); STREQ(b, "Mr. Brightside");   /* not an extension */
    dn_copy(b, sizeof b, "Vol. 2.5"); STREQ(b, "Vol. 2.5");
    dn_copy(b, sizeof b, ".mp3"); STREQ(b, ".mp3");                         /* nothing left: kept */
    dn_copy(b, sizeof b, "list.m3u8"); STREQ(b, "list");
    dn_copy(b, sizeof b, "x .Wav"); STREQ(b, "x");
    CHECK(dn_audio_ext("a/b.c/d") == NULL);
}
static void t_stream(void){
    /* 4 min MP3 at 320 kbps: 9.6 MB, 40 KB/s of audio */
    int64_t tot = 9600000; double dur = 240;
    int64_t fast = cad_stream_need(tot, dur, 1000000, 0, 3);
    CHECK(fast >= 120000 && fast <= 130000);                       /* a fast link: 3 s of audio is enough */
    int64_t unk = cad_stream_need(tot, dur, 0, 0, 3);
    CHECK(unk >= 2 * 120000 - 1 && unk < 300000);                  /* rate not measured: twice the lead */
    int64_t slow = cad_stream_need(tot, dur, 20000, 0, 3);
    CHECK(slow > tot / 2 && slow <= tot);                          /* half the audio rate: most of the file first */
    CHECK(cad_stream_need(tot, dur, 30000, tot - 1000, 3) == tot); /* never beyond the end */
    CHECK(cad_stream_need(1000, dur, 30000, 0, 3) == 1000);
    CHECK(cad_stream_byte_at(tot, dur, 120) == tot / 2);
    CHECK(cad_stream_byte_at(tot, dur, 300) == tot);
    /* a slow link that is exactly fast enough never stalls: bytes(t) >= played(t) for every t */
    int64_t need = cad_stream_need(tot, dur, 45000, 0, 3);
    double B = (double)tot / dur, t0 = 0;
    int ok = 1; for(double t = 0; t < dur; t += 1){ double have = need + 45000 * t; double play = B * (t - t0); if(have < (double)tot && have < play) ok = 0; }
    CHECK(ok);
    char n[200];
    cad_stream_name("夜に駆ける", "YOASOBI", "1a2b3c4d", "mp3", n, sizeof n); STREQ(n, "夜に駆ける - YOASOBI [1a2b3c4d].mp3");
    cad_stream_name("AC/DC: Live?", "", "x", "flac", n, sizeof n); STREQ(n, "AC-DC- Live [x].flac");
    cad_stream_name("..  ", NULL, "t", "ogg", n, sizeof n); STREQ(n, "Song [t].ogg");
    char longt[400] = ""; for(int i = 0; i < 60; i++) strcat(longt, "日");   /* 180 bytes: cut on a boundary */
    int l = cad_stream_name(longt, NULL, "t", "mp3", n, sizeof n);
    CHECK(l > 0 && l < 130);
    { const char *e = strstr(n, " [t]"); CHECK(e && (e - n) % 3 == 0); }
    cad_ranges r; memset(&r, 0, sizeof r);
    int64_t f, t;
    CHECK(cad_ranges_gap(&r, 0, 1000, &f, &t) && f == 0 && t == 1000);
    cad_ranges_add(&r, 0, 100);
    cad_ranges_add(&r, 500, 600);
    CHECK(r.n == 2);
    CHECK(cad_ranges_end_from(&r, 50) == 100 && cad_ranges_end_from(&r, 550) == 600 && cad_ranges_end_from(&r, 200) == 200);
    CHECK(cad_ranges_gap(&r, 520, 1000, &f, &t) && f == 600 && t == 1000);
    CHECK(cad_ranges_gap(&r, 0, 1000, &f, &t) && f == 100 && t == 500);
    cad_ranges_add(&r, 600, 1000);
    CHECK(cad_ranges_gap(&r, 700, 1000, &f, &t) && f == 100 && t == 500);   /* wraps to the first hole */
    cad_ranges_add(&r, 100, 500);
    CHECK(r.n == 1 && r.a[0] == 0 && r.b[0] == 1000);
    CHECK(!cad_ranges_gap(&r, 0, 1000, &f, &t));
}
static void t_end(void){
    cad_end_in e; memset(&e, 0, sizeof e);
    e.dur_ms = 200000; e.have_track = 1; e.ours = 1;
    e.playing = 1; e.pos_ms = e.max_pos_ms = 199500; e.played_ms = 199500;
    CHECK(cad_end_check(&e) == CAD_END_NO);                         /* still playing */
    e.playing = 0; e.idle_ms = 1300;
    CHECK(cad_end_check(&e) == CAD_END_NEAR_END);
    e.pos_ms = 0; e.max_pos_ms = 193000;                            /* position back to 0 at the stop */
    CHECK(cad_end_check(&e) == CAD_END_STOPPED);
    e.user_paused = 1;                                              /* a pause the person made: not an end... */
    e.pos_ms = 100000; e.max_pos_ms = 100000; e.idle_ms = 60000; e.played_ms = 100000;
    CHECK(cad_end_check(&e) == CAD_END_NO);
    e.user_paused = 0;                                              /* ...nor a headset pause mid-song */
    CHECK(cad_end_check(&e) == CAD_END_NO);
    e.have_track = 0; e.ours = 0;
    CHECK(cad_end_check(&e) == CAD_END_GONE);
    memset(&e, 0, sizeof e); e.dur_ms = 30000; e.have_track = 1; e.ours = 1; e.pos_ms = -1; e.max_pos_ms = 0;
    e.played_ms = 35000; e.idle_ms = 2000;                          /* no position ever reported */
    CHECK(cad_end_check(&e) == CAD_END_CLOCK);
    CHECK(!strcmp(cad_end_name(CAD_END_STOPPED), "stopped after the end"));
}
int main(void){
    t_json(); t_answers(); t_records(); t_sse(); t_commands(); t_http(); t_paths(); t_index_diff(); t_plays(); t_clock_state(); t_stream(); t_end(); t_dispname();
    printf("cadence_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
