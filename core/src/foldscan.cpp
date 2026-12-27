// src/foldscan.cpp
//
// NOT FROM ACE, and no tokens. Three reasons:
//
//   - Whether a row of Python opens a fold depends on the rows above it: "Args:"
//     in a docstring does not, ") -> int:" ends a def that opened earlier. The
//     gutter asks for every visible row on every paint, and answering from
//     tokens would keep the tokens of the whole file in memory.
//   - Text does not lose its place when a grammar does. YAML and Markdown were
//     one long string after a "run: |" or a code fence when this was written.
//   - A buffer with no grammar folds the same.
//
// What a row needs from above is one int, FoldSource::carry(). It is computed
// once per row and again only below an edit.
#include "aced/foldscan.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace aced {

namespace {

// How far a widget() may look for the end of a bracket before it says "yes"
// unseen. A bracket still open after this many rows has something to fold.
constexpr int kPeekRows = 2000;

bool isBlank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v'; }
bool isBlankRow(const FoldSource &src, int row) { return indentOf(src.line(row)) < 0; }

int nextContentRow(const FoldSource &src, int row) {
    for (int r = row + 1; r < src.lineCount(); ++r)
        if (!isBlankRow(src, r)) return r;
    return -1;
}

bool setRange(const FoldSource &src, int row, int endRow, FoldRange *out) {
    if (endRow <= row) return false;
    out->startRow = row;
    out->startColumn = static_cast<int>(src.line(row).size());
    out->endRow = endRow;
    out->endColumn = static_cast<int>(src.line(endRow).size());
    return true;
}

// One implementation answers both questions. `peek` stops as soon as the row is
// known to open something, so a marker and its fold cannot disagree and a
// marker does not cost a walk to the end of a long block.
class ScanFoldMode : public FoldMode {
public:
    FoldWidget widget(const FoldSource &src, int row) const override {
        FoldRange r;
        return row >= 0 && row < src.lineCount() && find(src, row, true, &r)
                   ? FoldWidget::Start
                   : FoldWidget::None;
    }
    bool range(const FoldSource &src, int row, FoldRange *out) const override {
        return row >= 0 && row < src.lineCount() && find(src, row, false, out);
    }

protected:
    virtual bool find(const FoldSource &src, int row, bool peek, FoldRange *out) const = 0;
};

// --- strings and brackets, for Python and TOML -------------------------------
//
// The carry, 0 between statements:
//   bits 0-2  the string a row starts inside, see Quote
//   bit  3    the row above ended in a backslash
//   bits 4+   bracket depth

enum Quote { NoQuote = 0, Triple1, Triple2, Single1, Single2 };

int makeCarry(int quote, bool joined, int depth) {
    return quote | (joined ? 8 : 0) | (depth << 4);
}
int quoteOf(int carry) { return carry & 7; }
int depthOf(int carry) { return carry >> 4; }

struct LineScan {
    int carry = 0;       // for the next row
    int minDepth = 0;    // lowest bracket depth reached on this row
    char last = 0;       // last character that is not blank, comment or string
    bool lastIsString = false;
};

LineScan scanLine(const std::string &line, int carry, bool toml) {
    LineScan s;
    int quote = quoteOf(carry);
    int depth = depthOf(carry);
    s.minDepth = depth;
    const int n = static_cast<int>(line.size());
    bool joined = false;
    int i = 0;
    while (i < n) {
        const char c = line[i];
        if (quote != NoQuote) {
            const char q = (quote == Triple1 || quote == Single1) ? '\'' : '"';
            // TOML's '...' strings are literal: 'C:\' ends at the quote.
            if (c == '\\' && !(toml && q == '\'')) {
                if (i + 1 >= n) joined = true;
                i += 2;
            } else if (c == q && (quote == Single1 || quote == Single2)) {
                quote = NoQuote;
                ++i;
            } else if (c == q && i + 2 < n && line[i + 1] == q && line[i + 2] == q) {
                quote = NoQuote;
                i += 3;
            } else {
                ++i;
            }
            s.last = 0;
            s.lastIsString = true;
            continue;
        }
        if (isBlank(c)) { ++i; continue; }
        if (c == '#') break;
        s.lastIsString = false;
        s.last = c;
        if (c == '\'' || c == '"') {
            const bool triple = i + 2 < n && line[i + 1] == c && line[i + 2] == c;
            quote = c == '\'' ? (triple ? Triple1 : Single1) : (triple ? Triple2 : Single2);
            i += triple ? 3 : 1;
            s.last = 0;
            s.lastIsString = true;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') {
            ++depth;
        } else if (c == ')' || c == ']' || c == '}') {
            depth = std::max(0, depth - 1);
            s.minDepth = std::min(s.minDepth, depth);
        } else if (c == '\\' && i + 1 == n) {
            joined = true;
        }
        ++i;
    }
    // A plain string that is not joined to the next row is finished, closed or
    // not. Only the triple ones run on.
    if ((quote == Single1 || quote == Single2) && !joined) quote = NoQuote;
    s.carry = makeCarry(quote, joined && !toml, depth);
    return s;
}

bool opensLater(char c) { return c == '(' || c == '[' || c == '{'; }

// A bracket or a triple-quoted string left open at the end of `row`, whose
// carry is `in`.
bool findOpen(const FoldSource &src, int row, int in, FoldSource::CarryStep step, bool toml,
              bool peek, FoldRange *out) {
    const LineScan here = scanLine(src.line(row), in, toml);
    const int rows = src.lineCount();
    const int limit = peek ? kPeekRows : rows;

    if (quoteOf(here.carry) != NoQuote) {
        // Still inside the one that opened above, or a "..." joined to the next
        // row by a backslash, which is not worth a marker.
        if (quoteOf(in) == quoteOf(here.carry) || quoteOf(here.carry) > Triple2) return false;
        for (int r = row + 1; r < rows; ++r) {
            if (r - row >= limit) return setRange(src, row, r, out);
            const int q = r + 1 < rows ? quoteOf(src.carry(r + 1, step))
                                       : quoteOf(step(src.line(r), src.carry(r, step)));
            if (q == NoQuote) return setRange(src, row, r, out);
        }
        return false;  // never closed
    }

    const int depth = depthOf(here.carry);
    if (depth <= here.minDepth) return false;
    const bool trailing = opensLater(here.last) && !here.lastIsString;
    // Not the last thing on its row: "foo(a," with the rest lined up below.
    // Worth a marker only at the start of a statement, and only when there is
    // more to hide than a wrapped line or two.
    if (!trailing && in != 0) return false;
    const int target = trailing ? depth : 1;
    for (int r = row + 1; r < rows; ++r) {
        if (r - row >= limit) return setRange(src, row, r, out);
        const LineScan s = scanLine(src.line(r), src.carry(r, step), toml);
        if (s.minDepth >= target) {
            // Text the carry gave up on, see pythonStep(): not our bracket.
            if (r + 1 < rows && src.carry(r + 1, step) != s.carry) return false;
            continue;
        }
        int end = r;
        // "}, {" closes one and opens the next. Stop a row short so that both
        // can be folded.
        if (trailing && opensLater(s.last) && depthOf(s.carry) > s.minDepth) end = r - 1;
        if (!trailing && end - row < 3) return false;
        return setRange(src, row, end, out);
    }
    return false;
}

// --- Python ------------------------------------------------------------------

// Words that start a statement and cannot start a row inside brackets. "if",
// "for", "else", "from", "lambda", "not" and "await" can.
bool startsStatement(const std::string &line) {
    static const std::array<const char *, 19> words = {
        "def",   "class",  "return", "import", "while",    "with",   "try",
        "except", "finally", "raise", "pass",   "break",    "continue", "del",
        "global", "nonlocal", "assert", "elif", "async def"};
    const int at = indentOf(line);
    if (at < 0) return false;
    for (const char *w : words) {
        const size_t n = std::strlen(w);
        if (line.compare(static_cast<size_t>(at), n, w) != 0) continue;
        const size_t next = static_cast<size_t>(at) + n;
        if (next >= line.size()) return true;
        const char c = line[next];
        // "class=..." and "with_x" are names, or a keyword argument typed wrong.
        if (c == ' ' || c == '\t' || c == ':' || c == '(') return true;
    }
    return false;
}

// A bracket nobody has closed yet, "foo(" as it is being typed, must not put
// every def below it inside an argument list.
int pythonCarryIn(const std::string &line, int carry) {
    return carry != 0 && quoteOf(carry) == NoQuote && startsStatement(line) ? 0 : carry;
}
int pythonStep(const std::string &line, int carry) {
    return scanLine(line, pythonCarryIn(line, carry), false).carry;
}

class PythonFold : public ScanFoldMode {
protected:
    bool find(const FoldSource &src, int row, bool peek, FoldRange *out) const override {
        const std::string &line = src.line(row);
        const int indent = indentOf(line);
        if (indent < 0) return false;
        const int in = carryIn(src, row);
        if (in != 0) return findOpen(src, row, in, pythonStep, false, peek, out);

        // The statement can run over several rows, "def f(" to ") -> int:". A
        // block belongs to the row it starts on, which is the one with the name.
        int last = row;
        while (last + 1 < src.lineCount() && carryIn(src, last + 1) != 0) {
            if (peek && last - row >= kPeekRows) return setRange(src, row, last, out);
            ++last;
        }
        const LineScan end = scanLine(src.line(last), carryIn(src, last), false);
        if (end.carry == 0 && end.last == ':') return block(src, row, last, indent, peek, out);
        return last > row && findOpen(src, row, in, pythonStep, false, peek, out);
    }

private:
    static int carryIn(const FoldSource &src, int row) {
        return pythonCarryIn(src.line(row), src.carry(row, pythonStep));
    }

    // `row` to the end of the block under a header whose ':' is on `last`.
    static bool block(const FoldSource &src, int row, int last, int indent, bool peek,
                      FoldRange *out) {
        int endRow = -1;
        for (int r = last + 1; r < src.lineCount(); ++r) {
            // Inside a string or a bracket, indentation means nothing.
            if (carryIn(src, r) == 0) {
                const std::string &l = src.line(r);
                const int at = indentOf(l);
                if (at < 0) continue;
                // A comment pulled out to the margin does not end a block, and
                // is part of it only if the block goes on below.
                if (at <= indent && l[static_cast<size_t>(at)] == '#') continue;
                if (at <= indent) break;
            }
            endRow = r;
            if (peek) break;
        }
        return endRow > 0 && setRange(src, row, endRow, out);
    }
};

// --- YAML --------------------------------------------------------------------

class YamlFold : public ScanFoldMode {
protected:
    bool find(const FoldSource &src, int row, bool peek, FoldRange *out) const override {
        const std::string &line = src.line(row);
        const int indent = indentOf(line);
        if (indent < 0 || line[static_cast<size_t>(indent)] == '#') return false;
        // "key:" with its list at the key's own indent, which YAML allows and
        // most Kubernetes and GitHub Actions files use somewhere.
        const bool listBelow = !isItem(line, indent) && endsWithColon(line);
        int endRow = -1;
        for (int r = row + 1; r < src.lineCount(); ++r) {
            const std::string &l = src.line(r);
            const int at = indentOf(l);
            if (at < 0) continue;
            if (at <= indent) {
                if (l[static_cast<size_t>(at)] == '#') continue;
                if (!(listBelow && at == indent && isItem(l, at))) break;
            }
            endRow = r;
            if (peek) break;
        }
        return endRow > 0 && setRange(src, row, endRow, out);
    }

private:
    static bool isItem(const std::string &l, int at) {
        const size_t i = static_cast<size_t>(at);
        return l[i] == '-' && (i + 1 >= l.size() || isBlank(l[i + 1]));
    }
    static bool endsWithColon(const std::string &l) {
        size_t n = l.size();
        for (size_t i = 1; i < n; ++i)
            if (l[i] == '#' && isBlank(l[i - 1])) { n = i; break; }
        while (n > 0 && isBlank(l[n - 1])) --n;
        return n > 0 && l[n - 1] == ':';
    }
};

// --- TOML and INI ------------------------------------------------------------

// "[name]" at the margin with nothing after it but a comment.
bool isSection(const std::string &line) {
    if (line.empty() || line[0] != '[') return false;
    const size_t close = line.rfind(']');
    if (close == std::string::npos || close < 2) return false;
    for (size_t i = close + 1; i < line.size(); ++i) {
        if (line[i] == '#' || line[i] == ';') return true;
        if (!isBlank(line[i])) return false;
    }
    return true;
}

bool isIniComment(const std::string &l, int at) {
    return at >= 0 && (l[static_cast<size_t>(at)] == '#' || l[static_cast<size_t>(at)] == ';');
}

// A section runs to the next one, less the blank rows between them and any
// comment sitting directly on top of the next header.
template <typename IsHeader>
bool sectionRange(const FoldSource &src, int row, IsHeader isHeader, bool peek,
                  FoldRange *out) {
    int next = row + 1;
    while (next < src.lineCount() && !isHeader(next)) {
        if (peek && !isIniComment(src.line(next), indentOf(src.line(next))) &&
            !isBlankRow(src, next))
            return setRange(src, row, next, out);
        ++next;
    }
    int end = next - 1;
    if (next < src.lineCount())
        while (end > row && isIniComment(src.line(end), indentOf(src.line(end)))) --end;
    while (end > row && isBlankRow(src, end)) --end;
    return setRange(src, row, end, out);
}

int tomlStep(const std::string &line, int carry) {
    return scanLine(line, carry, true).carry;
}

class TomlFold : public ScanFoldMode {
protected:
    bool find(const FoldSource &src, int row, bool peek, FoldRange *out) const override {
        const auto header = [&](int r) {
            return isSection(src.line(r)) && src.carry(r, tomlStep) == 0;
        };
        if (header(row)) return sectionRange(src, row, header, peek, out);
        return findOpen(src, row, src.carry(row, tomlStep), tomlStep, true, peek, out);
    }
};

class IniFold : public ScanFoldMode {
protected:
    bool find(const FoldSource &src, int row, bool peek, FoldRange *out) const override {
        const auto header = [&](int r) { return isSection(src.line(r)); };
        if (header(row)) return sectionRange(src, row, header, peek, out);
        // A value on the rows below its key, as in setup.cfg and tox.ini.
        const int indent = indentOf(src.line(row));
        if (indent < 0 || isIniComment(src.line(row), indent)) return false;
        const int next = nextContentRow(src, row);
        if (next < 0 || indentOf(src.line(next)) <= indent) return false;
        return indentationBlock(src, row, -1, out);
    }
};

// --- Markdown ----------------------------------------------------------------
//
// The carry is the open code fence: its length, negative for '~', 0 for none.

int fenceAt(const std::string &line, bool *bare) {
    const int at = indentOf(line);
    if (at < 0) return 0;
    const char c = line[static_cast<size_t>(at)];
    if (c != '`' && c != '~') return 0;
    size_t i = static_cast<size_t>(at);
    while (i < line.size() && line[i] == c) ++i;
    const int n = static_cast<int>(i) - at;
    if (n < 3) return 0;
    if (c == '`' && line.find('`', i) != std::string::npos) return 0;  // inline code
    while (i < line.size() && isBlank(line[i])) ++i;
    *bare = i >= line.size();
    return c == '~' ? -n : n;
}

int markdownStep(const std::string &line, int carry) {
    bool bare = false;
    const int f = fenceAt(line, &bare);
    if (carry == 0) return f;
    const bool closes = f != 0 && bare && (f > 0) == (carry > 0) && std::abs(f) >= std::abs(carry);
    return closes ? 0 : carry;
}

class MarkdownFold : public ScanFoldMode {
protected:
    bool find(const FoldSource &src, int row, bool peek, FoldRange *out) const override {
        if (src.carry(row, markdownStep) != 0) return false;
        const int rows = src.lineCount();
        if (markdownStep(src.line(row), 0) != 0) {
            for (int r = row + 1; r < rows; ++r) {
                if (peek && r - row >= kPeekRows) return setRange(src, row, r, out);
                if (markdownStep(src.line(r), src.carry(r, markdownStep)) == 0)
                    return setRange(src, row, r, out);
            }
            return false;
        }
        const int level = headingLevel(src.line(row));
        if (level == 0) return false;
        int endRow = -1;
        for (int r = row + 1; r < rows; ++r) {
            const int l = headingLevel(src.line(r));
            if (l != 0 && l <= level && src.carry(r, markdownStep) == 0) break;
            if (isBlankRow(src, r)) continue;
            endRow = r;
            if (peek) break;
        }
        return endRow > 0 && setRange(src, row, endRow, out);
    }

private:
    // "## Title". Underlined headings are left alone: "---" under a line is as
    // often a rule or the end of front matter.
    static int headingLevel(const std::string &l) {
        const int at = indentOf(l);
        if (at < 0 || at > 3) return 0;
        size_t i = static_cast<size_t>(at);
        while (i < l.size() && l[i] == '#') ++i;
        const int n = static_cast<int>(i) - at;
        if (n < 1 || n > 6) return 0;
        return i >= l.size() || isBlank(l[i]) ? n : 0;
    }
};

}  // namespace

const FoldMode *pythonFoldMode() { static const PythonFold m; return &m; }
const FoldMode *yamlFoldMode() { static const YamlFold m; return &m; }
const FoldMode *tomlFoldMode() { static const TomlFold m; return &m; }
const FoldMode *iniFoldMode() { static const IniFold m; return &m; }
const FoldMode *markdownFoldMode() { static const MarkdownFold m; return &m; }

}  // namespace aced
