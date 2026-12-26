// src/grammar.cpp
#include "aced/grammar.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <map>
#include <unordered_map>
#include <utility>

#include "aced/tokenizer.h"
#include "nlohmann/json.hpp"

using json = nlohmann::json;

namespace aced {

namespace {

// Where one language's grammar is in the corpus, from the quote that opens its
// name to the end of its value: `"python":{...}`.
struct Entry {
    std::uint64_t at = 0;
    std::uint64_t size = 0;
};
using Index = std::map<std::string, Entry>;

// Finds the entries of the corpus's one object without parsing what is in
// them, so the parsed form of 200 languages is never in memory for the sake of
// the two or three in use. Fed in pieces, so the text needn't be either.
//
// It checks what it needs to be sure of where an entry ends: strings closed,
// brackets paired, nothing cut off. A mistake inside a grammar is found when
// that language is asked for, and costs that language only.
class CorpusScanner {
public:
    bool feed(const char *data, std::size_t size) {
        for (std::size_t i = 0; i < size && ok_; ++i, ++at_) next(data[i]);
        return ok_;
    }
    bool finish() const { return ok_ && state_ == Done; }
    Index take() { return std::move(index_); }

private:
    enum State { Before, FirstName, Name, InName, Colon, Value, InValue, Comma, Done };

    static bool space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }

    void next(char c) {
        if (state_ == InName) {
            name_ += c;
            if (stringEnds(c)) state_ = Colon;
            return;
        }
        if (state_ == InValue && inString_) {
            if (stringEnds(c)) inString_ = false;
            return;
        }
        if (space(c)) return;
        switch (state_) {
        case Before: ok_ = c == '{'; state_ = FirstName; break;
        case FirstName:
        case Name:
            if (c == '}' && state_ == FirstName) { state_ = Done; break; }
            ok_ = c == '"';
            start_ = at_;
            name_ = c;
            state_ = InName;
            break;
        case Colon: ok_ = c == ':'; state_ = Value; break;
        case Value:
            // A grammar is an object. Anything else is not a corpus.
            ok_ = c == '{';
            open_ = "{";
            state_ = InValue;
            break;
        case InValue:
            if (c == '"') inString_ = true;
            else if (c == '{' || c == '[') open_ += c;
            else if (c == '}' || c == ']') {
                ok_ = open_.back() == (c == '}' ? '{' : '[');
                open_.pop_back();
                if (ok_ && open_.empty()) ok_ = keep();
            }
            break;
        case Comma:
            ok_ = c == ',' || c == '}';
            state_ = c == ',' ? Name : Done;
            break;
        case Done:
        case InName: ok_ = false; break;
        }
    }

    bool stringEnds(char c) {
        if (escaped_) { escaped_ = false; return false; }
        escaped_ = c == '\\';
        return c == '"';
    }

    bool keep() {
        const json name = json::parse(name_, nullptr, false);  // its escapes
        if (!name.is_string()) return false;
        index_[name.get<std::string>()] = {start_, at_ + 1 - start_};
        state_ = Comma;
        return true;
    }

    Index index_;
    State state_ = Before;
    std::uint64_t at_ = 0, start_ = 0;
    std::string name_;
    std::string open_;  // the brackets that are open in a value
    bool inString_ = false, escaped_ = false, ok_ = true;
};

bool indexFile(const std::string &path, Index *out) {
    std::ifstream f(path, std::ios::binary);
    CorpusScanner scan;
    std::vector<char> buffer(64 * 1024);
    while (f) {
        f.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (!scan.feed(buffer.data(), static_cast<std::size_t>(f.gcount()))) return false;
    }
    if (!f.eof() || !scan.finish()) return false;
    *out = scan.take();
    return true;
}

// One entry's text to its grammar, or null if this isn't that entry.
json grammarFrom(const std::string &mode, const std::string &text) {
    json parsed = json::parse("{" + text + "}", nullptr, false);
    if (!parsed.is_object() || parsed.size() != 1 || !parsed.contains(mode)) return json();
    return std::move(parsed[mode]);
}

}  // namespace

struct Grammar::Impl {
    // The corpus stays where it is: in the file, or in `text` for loadString().
    std::string path;
    std::string text;
    // mutable: tokenizer() is logically const (it observes the corpus) but
    // populates the cache on first use, and looks again at a file that has
    // been replaced.
    mutable Index index;
    mutable std::unordered_map<std::string, std::unique_ptr<Tokenizer>> cache;

    json read(const std::string &mode) const {
        const auto it = index.find(mode);
        if (it == index.end()) return json();
        const Entry &e = it->second;
        if (path.empty())
            return grammarFrom(mode, text.substr(static_cast<std::size_t>(e.at),
                                                 static_cast<std::size_t>(e.size)));
        std::ifstream f(path, std::ios::binary);
        std::string part(static_cast<std::size_t>(e.size), '\0');
        if (!f.seekg(static_cast<std::streamoff>(e.at)) ||
            !f.read(&part[0], static_cast<std::streamsize>(part.size())))
            return json();
        return grammarFrom(mode, part);
    }
};

Grammar::Grammar() : impl_(std::make_unique<Impl>()) {}
Grammar::~Grammar() = default;

bool Grammar::loadFile(const std::string &path) {
    if (!std::ifstream(path, std::ios::binary)) {
        error_ = "cannot open " + path;
        return false;
    }
    Index index;
    if (!indexFile(path, &index)) {
        error_ = "grammar corpus is not a JSON object of grammars";
        return false;
    }
    impl_->path = path;
    impl_->text.clear();
    impl_->index = std::move(index);
    impl_->cache.clear();
    error_.clear();
    return true;
}

bool Grammar::loadString(const std::string &text) {
    CorpusScanner scan;
    if (!scan.feed(text.data(), text.size()) || !scan.finish()) {
        error_ = "grammar corpus is not a JSON object of grammars";
        return false;
    }
    impl_->path.clear();
    impl_->text = text;
    impl_->index = scan.take();
    impl_->cache.clear();
    error_.clear();
    return true;
}

bool Grammar::has(const std::string &mode) const { return impl_->index.count(mode) != 0; }

std::vector<std::string> Grammar::modes() const {
    std::vector<std::string> out;
    out.reserve(impl_->index.size());
    for (const auto &entry : impl_->index) out.push_back(entry.first);
    return out;  // sorted: the index is
}

const Tokenizer *Grammar::tokenizer(const std::string &mode) const {
    auto hit = impl_->cache.find(mode);
    if (hit != impl_->cache.end()) return hit->second.get();
    if (!has(mode)) return nullptr;

    json grammar = impl_->read(mode);
    // The file may have been replaced since, by an update of the application:
    // the entries are somewhere else in the new one.
    Index again;
    if (grammar.is_null() && !impl_->path.empty() && indexFile(impl_->path, &again)) {
        impl_->index = std::move(again);
        grammar = impl_->read(mode);
    }
    if (!grammar.is_object()) return nullptr;

    auto tk = std::make_unique<Tokenizer>(grammar);
    const Tokenizer *raw = tk.get();
    impl_->cache.emplace(mode, std::move(tk));
    return raw;
}

std::string Grammar::modeForFilename(const std::string &filename) {
    // Strip any directory part.
    size_t slash = filename.find_last_of("/\\");
    std::string base = slash == std::string::npos ? filename : filename.substr(slash + 1);

    std::string lower = base;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    // Extensionless files people actually open in an editor.
    static const std::map<std::string, std::string> kByName = {
        {"makefile", "makefile"},   {"gnumakefile", "makefile"},
        {"dockerfile", "dockerfile"}, {"cmakelists.txt", "makefile"},
        {"rakefile", "ruby"},       {"gemfile", "ruby"},
        {"vagrantfile", "ruby"},    {"jenkinsfile", "groovy"},
        {"pkgbuild", "sh"},         {".bashrc", "sh"},
        {".zshrc", "sh"},           {".profile", "sh"},
        {".gitconfig", "ini"},      {".gitignore", "gitignore"},
    };
    auto byName = kByName.find(lower);
    if (byName != kByName.end()) return byName->second;

    size_t dot = lower.find_last_of('.');
    if (dot == std::string::npos || dot + 1 >= lower.size()) return {};
    std::string ext = lower.substr(dot + 1);

    // Extensions whose ace mode name is not just the extension. Anything not
    // listed falls through to the extension itself, which is right far more
    // often than it is wrong (json, xml, css, lua, sql, ada, ...).
    static const std::map<std::string, std::string> kByExt = {
        {"c", "c_cpp"},        {"h", "c_cpp"},        {"cc", "c_cpp"},
        {"cpp", "c_cpp"},      {"cxx", "c_cpp"},      {"hpp", "c_cpp"},
        {"hh", "c_cpp"},       {"js", "javascript"},  {"mjs", "javascript"},
        {"cjs", "javascript"}, {"ts", "typescript"},  {"py", "python"},
        {"pyw", "python"},     {"rb", "ruby"},        {"rs", "rust"},
        {"go", "golang"},      {"kt", "kotlin"},      {"kts", "kotlin"},
        {"cs", "csharp"},      {"fs", "fsharp"},      {"pl", "perl"},
        {"pm", "perl"},        {"yml", "yaml"},       {"md", "markdown"},
        {"markdown", "markdown"}, {"htm", "html"},    {"sh", "sh"},
        {"bash", "sh"},        {"zsh", "sh"},         {"ps1", "powershell"},
        {"bat", "batchfile"},  {"cmd", "batchfile"},  {"tf", "terraform"},
        {"tfvars", "terraform"}, {"conf", "ini"},     {"cfg", "ini"},
        {"toml", "toml"},      {"vim", "vim"},        {"ex", "elixir"},
        {"exs", "elixir"},     {"erl", "erlang"},     {"hrl", "erlang"},
        {"clj", "clojure"},    {"cljs", "clojure"},   {"m", "objectivec"},
        {"mm", "objectivec"},  {"swift", "swift"},    {"jsonc", "json"},
        {"tsx", "tsx"},        {"jsx", "jsx"},        {"vue", "vue"},
        {"proto", "protobuf"}, {"gradle", "groovy"},  {"tex", "latex"},
    };
    auto byExt = kByExt.find(ext);
    if (byExt != kByExt.end()) return byExt->second;
    return ext;
}

}  // namespace aced
