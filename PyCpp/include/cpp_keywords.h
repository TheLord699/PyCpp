#ifndef PYCPP_CPP_KEYWORDS_H
#define PYCPP_CPP_KEYWORDS_H
// C++ keywords that are not PyCPP keywords. PyCPP lets you use them as ordinary names
// (`new`, `delete`, `default`, `switch`, ...). The lexer renames them so the generated C++
// compiles, and the name you wrote stays recoverable:
//
//     new   -> new_        new_  -> new__       new__ -> new___      (a keyword followed by
//                                                                      any number of '_')
//     every other name is unchanged
//
// That mapping is one-to-one, so two different names never become the same C++ name, and
// unmangleKeyword() gives the written name back (used by diagnostics and module paths).
//
// Not in the table, because generated or hand-written C++ needs them as they are:
// this, const, enum, true, false, nullptr, the type words long/short/signed/unsigned,
// and the operator-like words sizeof, decltype, typeid, noexcept, volatile, *_cast.
//
// `union` is also the name of the Python set method: the built-in method table, the
// runtime and the code generator spell it `union_` (see builtin_methods.h).

#include <string>
#include <unordered_set>

namespace pycpp {

inline const std::unordered_set<std::string>& mangledKeywords() {
    static const std::unordered_set<std::string> words = {
        "new", "delete", "default", "switch", "union", "register", "explicit", "namespace", "double",
        "operator", "private", "protected", "public", "friend", "virtual", "static", "mutable",
        "inline", "extern", "goto", "do", "typedef", "throw", "catch", "using", "export",
        "concept", "requires", "consteval", "constinit", "co_await", "co_return", "co_yield",
        "thread_local", "asm", "alignas", "xor", "bitand", "bitor", "compl", "not_eq",
        "and_eq", "or_eq", "xor_eq", "alignof", "static_assert", "char8_t", "char16_t", "char32_t",
        "wchar_t", "reflexpr"
    };
    return words;
}

inline bool isIdentChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// `new`, `new_`, `new__`, ...: a keyword followed by any number of underscores
inline bool isKeywordFamily(const std::string& name) {
    size_t end = name.size();
    while (end > 0 && name[end - 1] == '_') --end;
    return end > 0 && mangledKeywords().count(name.substr(0, end)) > 0;
}

// the name as it is written in the generated C++
inline std::string mangleKeyword(const std::string& name) {
    return isKeywordFamily(name) ? name + "_" : name;
}

// the inverse of mangleKeyword: new_ -> new, new__ -> new_. A name that was not renamed
// (it has no trailing '_' after a keyword) is returned as it is.
inline std::string unmangleKeyword(const std::string& name) {
    if (name.size() > 1 && name.back() == '_' && isKeywordFamily(name)) return name.substr(0, name.size() - 1);
    return name;
}

// A diagnostic text with every renamed name turned back into the written one
inline std::string unmangleInText(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        if (!isIdentChar(text[i])) { out += text[i++]; continue; }
        size_t j = i;
        while (j < text.size() && isIdentChar(text[j])) ++j;
        out += unmangleKeyword(text.substr(i, j - i));
        i = j;
    }
    return out;
}

} // namespace pycpp
#endif
