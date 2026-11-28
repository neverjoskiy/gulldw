// GullDW host-side unit tests: compiles util.cpp + json.cpp with the system
// g++ and verifies the pure-logic helpers. Run: tools/host_test.sh
#include <cassert>
#include <cstdio>
#include <string>

#include "../source/json.hpp"
#include "../source/util.hpp"

static int g_failed = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            g_failed++;                                                 \
        }                                                               \
    } while (0)

static void test_strings() {
    CHECK(util::trim("  hello \t") == "hello");
    CHECK(util::to_lower("MiXeD") == "mixed");
    CHECK(util::starts_with("https://a", "https://"));
    CHECK(util::ends_with("x.pkg", ".pkg"));
    CHECK(util::replace_all("a/b/c", "/", "_") == "a_b_c");

    // url_filename
    CHECK(util::url_filename("https://host/path/Game.Update.v1.01.pkg") ==
          "Game.Update.v1.01.pkg");
    CHECK(util::url_filename("https://host/path/file.pkg?query=1") == "file.pkg");
    CHECK(util::url_filename("https://host/") == "");
    CHECK(util::url_filename("notaurl") == "");

    // sanitize_filename
    std::string s1 = util::sanitize_filename("../../evil");
    CHECK(s1.find('/') == std::string::npos);   // no path separators survive
    CHECK(!util::starts_with(s1, ".."));        // no traversal prefix
    CHECK(util::sanitize_filename("a/b\\c") == "a_b_c");
    CHECK(util::sanitize_filename("with\x01" "ctrl") == "withctrl");
    CHECK(util::sanitize_filename("") == "download.pkg");
    CHECK(util::sanitize_filename("..") != "..");

    // human sizes
    CHECK(util::human_size(0) == "0 B");
    CHECK(util::human_size(1024 * 1024 * 1024) == "1.00 GB");
    CHECK(util::human_size(512) == "512 B");
    printf("  strings: ok\n");
}

static void test_utf() {
    // ASCII
    std::vector<uint16_t> u16 = util::utf8_to_utf16("abc");
    CHECK(u16.size() == 4);
    std::string back = util::utf16_to_utf8(u16.data(), u16.size());
    CHECK(back == "abc");
    // 2-byte UTF-8 (U+00E9 = é)
    std::vector<uint16_t> u16b = util::utf8_to_utf16("caf\xc3\xa9");
    CHECK(u16b.size() == 5);
    std::string backb = util::utf16_to_utf8(u16b.data(), u16b.size());
    CHECK(backb == "caf\xc3\xa9");
    // surrogate pair (U+1F600)
    std::vector<uint16_t> u16c = util::utf8_to_utf16("\xF0\x9F\x98\x80");
    CHECK(u16c.size() == 3); // 2 surrogates + terminator
    std::string backc = util::utf16_to_utf8(u16c.data(), u16c.size());
    CHECK(backc == "\xF0\x9F\x98\x80");
    printf("  utf: ok\n");
}

static void test_json() {
    bool ok = false;
    mini::Json j = mini::Json::parse(
        "{\"url\":\"http://x/y.pkg\",\"threads\":8,\"name\":\"a b\",\"nested\":{\"ok\":true,"
        "\"arr\":[1,2,3]},\"esc\":\"a\\\"b\\u00e9\"}",
        &ok);
    CHECK(ok);
    CHECK(j.get_str("url") == "http://x/y.pkg");
    CHECK(j.get_num("threads") == 8);
    CHECK(j.get_str("name") == "a b");
    CHECK(j.at("nested").get_bool("ok"));
    CHECK(j.at("nested").at("arr").arr.size() == 3);
    CHECK(j.get_str("esc") == "a\"b\xc3\xa9");
    CHECK(j.get_num("missing", 42.0) == 42.0);

    // round trip
    mini::Json out;
    out.type = mini::Json::Type::Obj;
    out.obj["name"] = mini::Json::str_val("quote\"back\\slash\n");
    out.obj["id"] = mini::Json::num_val(12345);
    std::string dump = out.dump();
    mini::Json back2 = mini::Json::parse(dump, &ok);
    CHECK(ok);
    CHECK(back2.get_str("name") == "quote\"back\\slash\n");
    CHECK(back2.get_num("id") == 12345);

    // malformed
    mini::Json bad = mini::Json::parse("{oops", &ok);
    CHECK(!ok);
    printf("  json: ok\n");
}

static void test_files() {
    std::string path = "/tmp/gulldw_test_file.txt";
    CHECK(util::atomic_write_text(path, "hello world"));
    std::string content;
    CHECK(util::read_text_file(path, content));
    CHECK(content == "hello world");
    CHECK(util::file_exists(path));
    CHECK(util::file_size(path) == 11);
    CHECK(util::delete_file(path));
    CHECK(!util::file_exists(path));

    CHECK(util::mkdir_p("/tmp/gulldw_test_dir/a/b"));
    CHECK(util::file_exists("/tmp/gulldw_test_dir/a/b"));
    printf("  files: ok\n");
}

int main() {
    printf("GullDW host tests:\n");
    test_strings();
    test_utf();
    test_json();
    test_files();
    if (g_failed == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failed);
    return 1;
}
