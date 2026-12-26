// tests/test_grammar.cpp
#include "aced/grammar.h"

#include <cstdio>
#include <fstream>
#include <sstream>

#include "aced/document.h"
#include "aced/tokenizer.h"
#include "harness.h"

using namespace aced;

static Grammar &corpus() {
    static Grammar g;
    static bool loaded = g.loadFile(ACED_GRAMMARS_PATH);
    (void)loaded;
    return g;
}

TEST(corpus_loads) {
    CHECK(corpus().error().empty());
    CHECK(corpus().modes().size() > 150);
}

TEST(known_modes_present) {
    for (const char *m : {"javascript", "python", "c_cpp", "json", "yaml", "golang"})
        CHECK(corpus().has(m));
}

TEST(unknown_mode_is_null_not_a_throw) {
    CHECK(corpus().tokenizer("no_such_language_here") == nullptr);
}

TEST(tokenizer_is_cached) {
    const Tokenizer *a = corpus().tokenizer("javascript");
    const Tokenizer *b = corpus().tokenizer("javascript");
    CHECK(a != nullptr);
    CHECK(a == b);
}

TEST(tokenizes_javascript) {
    const Tokenizer *tk = corpus().tokenizer("javascript");
    CHECK(tk != nullptr);
    if (!tk) return;
    auto r = tk->tokenize("function f(a) { return a * 2; }", "start");
    CHECK(r.tokens.size() > 5);
    CHECK_EQ(r.tokens[0].type, std::string("storage.type"));
    CHECK_EQ(r.tokens[0].value, std::string("function"));
}

TEST(state_threads_across_rows) {
    const Tokenizer *tk = corpus().tokenizer("c_cpp");
    CHECK(tk != nullptr);
    if (!tk) return;
    Document d("/* open\nstill inside\n*/ done");
    std::string state = "start";
    std::vector<std::string> stack;
    std::vector<std::string> firstTypes;
    for (int r = 0; r < d.lineCount(); ++r) {
        auto res = tk->tokenize(d.line(r), state, stack);
        state = res.state;
        stack = res.stack;
        firstTypes.push_back(res.tokens.empty() ? "" : res.tokens[0].type);
    }
    // Row 1 is entirely inside the block comment opened on row 0; if state were
    // not threaded it would come back as plain text.
    CHECK(firstTypes[1].find("comment") != std::string::npos);
}

TEST(keyword_table_survived_the_export) {
    const Tokenizer *tk = corpus().tokenizer("python");
    CHECK(tk != nullptr);
    if (!tk) return;
    auto r = tk->tokenize("import os", "start");
    CHECK(!r.tokens.empty());
    if (!r.tokens.empty()) CHECK_EQ(r.tokens[0].type, std::string("keyword"));
}

TEST(every_grammar_builds_without_a_broken_state) {
    int modes = 0, withBadStates = 0;
    for (const auto &m : corpus().modes()) {
        const Tokenizer *tk = corpus().tokenizer(m);
        if (!tk) continue;
        ++modes;
        if (!tk->badStates().empty()) ++withBadStates;
    }
    std::fprintf(stderr, "    %d grammars built, %d with a rejected regex\n", modes, withBadStates);
    CHECK(modes > 150);
    // A handful use JS-only regex features PCRE2 will not take; the rule is
    // skipped and the rest of the grammar still works. Guard against that set
    // growing silently.
    CHECK(withBadStates <= 10);
}

TEST(mode_for_filename) {
    CHECK_EQ(Grammar::modeForFilename("main.cpp"), std::string("c_cpp"));
    CHECK_EQ(Grammar::modeForFilename("/a/b/app.py"), std::string("python"));
    CHECK_EQ(Grammar::modeForFilename("Makefile"), std::string("makefile"));
    CHECK_EQ(Grammar::modeForFilename("config.yml"), std::string("yaml"));
    CHECK_EQ(Grammar::modeForFilename("data.json"), std::string("json"));
    CHECK_EQ(Grammar::modeForFilename("noextension"), std::string());
}

TEST(tokens_tile_the_line_in_every_mode) {
    // THE INVARIANT EVERYTHING DOWNSTREAM ASSUMES. Token values laid end to end
    // must reconstruct the line exactly: LineCache turns them into format runs
    // by accumulating byte offsets, and TokenChain locates brackets the same
    // way. A dropped token is not a missing colour, it is a hole -- every run
    // after it lands one position to the left.
    //
    // This is how the javascript grammar's bare "[{}]" rule was found. It
    // produced an empty token type, the emit path dropped empty-typed tokens,
    // and every brace in every JS file vanished from the stream.
    static Grammar g;
    if (!g.loadFile(ACED_GRAMMARS_PATH)) { CHECK(false); return; }

    const std::vector<std::string> lines = {
        "function a() {",
        "} else {",
        "  if (x) { return \"}\"; }",
        "d = {'a': 1}",
        "#include <stdio.h>",
        "/* comment */ code();",
        "  x = [1, 2, 3]  # trailing",
        "<div class=\"a\">text</div>",
        "SELECT * FROM t WHERE a = 1;",
        "",
        "   ",
        "\tindented\twith\ttabs",
    };

    int checked = 0, holes = 0;
    std::string firstBad;
    for (const std::string &mode : g.modes()) {
        const Tokenizer *tk = g.tokenizer(mode);
        if (!tk) continue;
        std::string state = "start";
        std::vector<std::string> stack;
        for (const std::string &line : lines) {
            auto res = tk->tokenize(line, state, stack);
            std::string rebuilt;
            for (const auto &t : res.tokens) rebuilt += t.value;
            ++checked;
            if (rebuilt != line) {
                ++holes;
                if (firstBad.empty())
                    firstBad = mode + ": [" + line + "] -> [" + rebuilt + "]";
            }
            state = res.state;
            stack = res.stack;
        }
    }
    std::fprintf(stderr, "    %d mode/line pairs tiled, %d holes\n", checked, holes);
    if (holes && !firstBad.empty())
        std::fprintf(stderr, "    first: %s\n", firstBad.c_str());
    CHECK_EQ(holes, 0);
}

namespace {
std::string readAll(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
void writeAll(const std::string &path, const std::string &text) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}
std::string typeOf(const Grammar &g, const std::string &mode, const std::string &line) {
    const Tokenizer *tk = g.tokenizer(mode);
    if (!tk) return "<null>";
    const auto r = tk->tokenize(line, "start");
    return r.tokens.empty() ? "" : r.tokens[0].type;
}
const char *kTiny =
    R"({"a": {"start": [{"regex": "x", "token": "one"}]}, "b":{"start":[{"regex":"x","token":"two"}]}})";
}  // namespace

TEST(every_language_in_the_corpus_can_be_read) {
    Grammar file, text;
    CHECK(file.loadFile(ACED_GRAMMARS_PATH));
    CHECK(text.loadString(readAll(ACED_GRAMMARS_PATH)));
    CHECK(file.modes() == text.modes());
    CHECK(text.tokenizer("python") != nullptr);
    for (const std::string &m : file.modes()) {
        CHECK(file.tokenizer(m) != nullptr);
    }
}

// The raw strings are in variables because MSVC loses its place in one that is
// a macro's argument.
TEST(a_corpus_is_split_where_its_languages_are) {
    Grammar g;
    CHECK(g.loadString(kTiny));
    CHECK_EQ(g.modes().size(), size_t(2));
    CHECK_EQ(typeOf(g, "a", "x"), std::string("one"));
    CHECK_EQ(typeOf(g, "b", "x"), std::string("two"));
    CHECK(g.tokenizer("c") == nullptr);
    // Brackets, quotes and backslashes in a string are not structure, and a
    // name can have escapes.
    const char *raw1 = R"( {"q\u0041" : {"start":[{"regex":"[{\"}\\\\]","token":"br}ace\\"}]} , "z":{}} )";
    CHECK(g.loadString(raw1));
    CHECK(g.has("qA"));
    CHECK(g.has("z"));
    CHECK_EQ(typeOf(g, "qA", "{"), std::string("br}ace\\"));
    CHECK(g.loadString("{}"));
    CHECK(g.modes().empty());
}

TEST(a_corpus_that_is_cut_off_or_not_one_is_refused) {
    const std::string whole = kTiny;
    for (size_t n = 0; n < whole.size(); ++n) {
        Grammar g;
        CHECK(!g.loadString(whole.substr(0, n)));
        CHECK(!g.error().empty());
    }
    for (const char *bad : {"[]", "null", "{\"a\":1}", "{\"a\":{}}x", "{\"a\":{},}", "{\"a\":{]}",
                            "{\"a\" {}}", "{a:{}}"}) {
        Grammar g;
        CHECK(!g.loadString(bad));
    }
    // A failed load leaves the languages there were.
    Grammar g;
    CHECK(g.loadString(kTiny));
    CHECK(!g.loadString("{"));
    CHECK(g.has("a"));
}

TEST(a_mistake_in_one_grammar_is_that_languages_only) {
    Grammar g;
    const char *raw2 = R"({"bad":{"start": oops},"b":{"start":[{"regex":"x","token":"two"}]}})";
    CHECK(g.loadString(raw2));
    CHECK(g.tokenizer("bad") == nullptr);
    CHECK_EQ(typeOf(g, "b", "x"), std::string("two"));
}

TEST(a_corpus_replaced_while_in_use_is_read_again) {
    const std::string path = "test_grammar_replaced.json";
    writeAll(path, kTiny);
    Grammar g;
    CHECK(g.loadFile(path));
    const Tokenizer *a = g.tokenizer("a");
    writeAll(path, R"({"first":{"start":[]},"b":{"start":[{"regex":"x","token":"new"}]}})");
    CHECK_EQ(typeOf(g, "b", "x"), std::string("new"));
    CHECK(g.tokenizer("a") == a);  // what is in use stays
    std::remove(path.c_str());
    CHECK(g.tokenizer("first") == nullptr);  // gone, and no more than that
}
