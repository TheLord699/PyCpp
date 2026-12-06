#ifndef PYCPP_ERROR_CODES_H
#define PYCPP_ERROR_CODES_H
// Stable diagnostic codes.
//
// Every error and warning PyCPP reports carries one of these codes, e.g.
//     error[E0101]: cannot find 'scor' in this scope
//     warning[W0001]: unused variable 'tmp'
// Codes never change meaning once released, so they can be documented, searched for and
// tested precisely. `pycpp --explain E0101` prints the explanation below.
//
// Warnings also have a short name. `# allow: <name>` (or `# allow: W0001`) at the end of
// a line, or on a comment line of its own directly above it, silences that warning there.

#include <cctype>
#include <cstring>
#include <string>

namespace pycpp {

struct CodeInfo {
    const char* code;         // E0101 / W0001
    const char* name;         // short name, used by `# allow:` (warnings) and JSON output
    const char* title;        // one line
    const char* explanation;  // shown by --explain
};

inline const CodeInfo* codeTable(size_t& count) {
    static const CodeInfo table[] = {
        // ---- syntax (E00xx) ----
        {"E0001", "unexpected-character", "a character that is not part of PyCPP syntax",
         "The lexer found a character that cannot start any token, such as `$` or `?`.\n"
         "Remove it, or put it inside a string literal."},
        {"E0002", "unterminated-string", "a string literal is not closed before the end of the line",
         "String literals must start and end on the same line:\n"
         "    print(\"hello)     # error\n"
         "    print(\"hello\")    # ok"},
        {"E0003", "expected-colon", "a block header is missing its ':'",
         "`def`, `class`, `struct`, `if`, `elif`, `else`, `for`, `while`, `try`, `except`,\n"
         "`finally`, `match` and `case` headers end with ':' followed by an indented block."},
        {"E0004", "indentation", "the indentation does not match the block structure",
         "A block must be indented more than its header, and every line of a block must use\n"
         "the same indentation (a tab counts as 4 spaces)."},
        {"E0005", "stray-token", "unexpected text after the end of a statement",
         "PyCPP has one statement per line and no ';' separator:\n"
         "    x: int = 1 y: int = 2    # error\n"
         "Put each statement on its own line."},
        {"E0006", "expected-expression", "a value, name or call was expected",
         "The parser needed an expression here (a literal, a name, a call, ...) but found\n"
         "something else, or the line ended."},
        {"E0007", "unclosed-bracket", "a '(', '[' or '{' is not closed",
         "Every opening bracket needs a matching closing bracket. Inside brackets a\n"
         "statement may continue on the next lines."},
        {"E0008", "invalid-assignment-target", "the left side of '=' cannot be assigned to",
         "Only a variable, a member (a.b), an element (a[i]) or a dereference (*p) can be\n"
         "assigned to. `f() = 1` and `1 = x` are errors."},
        {"E0009", "chained-comparison", "chained comparisons were not supported (no longer reported)",
         "Older PyCPP versions rejected `a < b < c`. Chained comparisons are now supported and\n"
         "behave as in Python: each operand is evaluated once and evaluation stops at the\n"
         "first comparison that is false. This code is no longer reported."},
        {"E0010", "literal-out-of-range", "an integer literal does not fit in 64 bits",
         "Integer literals up to 9223372036854775807 are supported. Literals that do not fit\n"
         "in `int` have type i64. Use a float literal for larger magnitudes."},
        {"E0011", "unsupported-feature", "a Python feature PyCPP does not implement",
         "Some Python keywords (global, nonlocal, ':=', unsupported decorators such as @property, ...) have no PyCPP\n"
         "equivalent yet. The message names the feature and suggests an alternative."},
        {"E0012", "expected-type", "a type was expected",
         "Write a type such as int, float, str, bool, list[int], dict[str, int], *Node or a\n"
         "class name."},
        {"E0013", "syntax", "other syntax error",
         "The parser could not understand this line. The message describes what it expected."},
        {"E0014", "bad-fstring", "an f-string replacement field is malformed",
         "Inside an f-string, `{expr}` or `{expr:spec}` inserts a value; `{{` and `}}` are\n"
         "literal braces. Every '{' needs a matching '}' and the expression must not be empty:\n"
         "    f\"total: {n:5d}\"   f\"{{literal}}\""},

        // ---- names and types (E01xx) ----
        {"E0101", "unknown-name", "a name is used that was never declared",
         "Variables, functions and classes must be declared before they are used. Check the\n"
         "spelling; the message suggests the closest known name."},
        {"E0102", "unknown-type", "a type name is not known",
         "The type is not a built-in type, and no class or struct of that name was defined or\n"
         "imported. Declare it, or import it with `from module import Name`."},
        {"E0103", "duplicate-definition", "a name is defined twice in the same scope",
         "Two declarations of the same name in one scope are not allowed. Rename one of them,\n"
         "or assign without a type to reuse the existing variable: `x = 5`."},
        {"E0104", "mismatched-types", "a value of the wrong type is stored in a variable",
         "Declarations and assignments must store a value of a compatible type. Arithmetic types\n"
         "convert implicitly; anything else needs an explicit conversion such as int(x) or str(x)."},
        {"E0105", "mismatched-return", "a returned value does not match the declared return type",
         "`return value` must produce the type written after '->' in the function header."},
        {"E0106", "wrong-argument-count", "a call passes too many or too few arguments",
         "The number of arguments must match the parameters of the function, method or\n"
         "constructor (parameters with a default value may be left out)."},
        {"E0107", "mismatched-argument", "an argument has the wrong type",
         "Each argument must be compatible with the type of its parameter."},
        {"E0108", "statement-outside-function", "executable code at the top level of a file",
         "Only declarations (def, class, struct, imports, typed variables) may appear at the top\n"
         "level. Put statements inside a function such as `def main() -> int:`."},
        {"E0109", "return-outside-function", "'return' outside a function",
         "`return` can only be used inside a def."},
        {"E0110", "misplaced-control-flow", "a statement is used where it is not allowed",
         "Examples: `defer`, `try` and `raise` outside a function; `return`, `break` or\n"
         "`continue` inside a defer or finally block; a bare `raise` outside an except block."},
        {"E0111", "bad-match", "a match statement is malformed",
         "Cases after `case _:` can never run, a value may appear in only one case, and every\n"
         "pattern must have the type of the match subject."},
        {"E0112", "unknown-member", "a method or attribute does not exist on a class",
         "The class (and its base classes) define no method or attribute of that name. The\n"
         "message suggests the closest existing one."},
        {"E0113", "bad-super", "super() is used incorrectly",
         "`super()` refers to the base class of the class being defined, so it can only be\n"
         "used inside a method of a class that has a base class. In __init__,\n"
         "`super().__init__(...)` must be the first statement, because C++ constructs the base\n"
         "class before the derived one, and its arguments cannot use `self`."},
        {"E0114", "cannot-infer", "the type of a variable cannot be inferred",
         "`x = value` declares x with the type of value. Some values carry no element type\n"
         "(`[]`, `{}`, `list()`, `dict()`, `None`) or no value at all (a call to a function that\n"
         "returns void); declare those explicitly: `x: list[int] = []`."},
        {"E0115", "not-callable", "something that is not a function is called",
         "Only functions, methods, classes (constructors) and lambdas can be called."},
        {"E0116", "use-after-move", "a variable is used after its value was moved away",
         "move(x) hands x's value over (to another variable, a function or a container). After\n"
         "that x holds nothing useful: give it a new value before using it again."},
        {"E0117", "not-copyable", "a value that has a single owner is copied",
         "A box[T], or a class or struct with __del__, has exactly one owner, so it cannot be\n"
         "copied (the copy would free or clean up the same thing twice). Hand it over with\n"
         "move(x), lend it as a reference (&T) or pointer (*T), or use shared[T]."},
        {"E0118", "use-after-free", "a pointer is used after mem.free",
         "After mem.free(p) the object is gone and p points at freed memory. Use p only before\n"
         "freeing it, or give it a new value first. box[T] frees itself and cannot be misused this way."},
        {"E0119", "double-free", "the same pointer is freed twice",
         "mem.free(p) on a pointer that was already freed corrupts memory. Free each object\n"
         "exactly once; box[T] does this automatically."},
        {"E0120", "dangling-pointer", "a pointer or reference outlives what it points to",
         "A pointer to a local variable (or the object owned by a local box) is returned or\n"
         "stored where it outlives the function. When the function returns, the variable is\n"
         "gone and the pointer dangles. Return the value itself, or a box[T] / shared[T]."},
        {"E0121", "changed-while-iterating", "a collection is resized while a loop goes through it",
         "Adding or removing elements of a list, dict or set inside `for x in it:` invalidates\n"
         "the loop (in C++ this is undefined behaviour, usually a crash). Loop over a copy\n"
         "(for x in list(xs):) or collect the changes and apply them after the loop."},
        {"E0122", "aliased-references", "one variable is passed to two & parameters of the same call",
         "Reported with --borrow-check. Two references to the same object let a function change\n"
         "it through one while reading it through the other. Pass a copy for one of them."},
        {"E0123", "borrow-escapes", "a borrowed pointer is stored where it may outlive its owner",
         "Reported with --borrow-check. A *T parameter, or &x, is borrowed: the caller owns the\n"
         "object and may free it. Storing it in a field, a container or a global can leave it\n"
         "dangling. Store a shared[T] (or weak[T]) instead, or take ownership with box[T]."},
        {"E0124", "smart-pointer-misuse", "a smart pointer is used in a way that bypasses its ownership",
         "box[T] and shared[T] free their object themselves: do not mem.free them (assign None\n"
         "to free early). A weak[T] may outlive its object: call .lock() and check for None\n"
         "before using it."},
        {"E0125", "memory-leak", "memory from mem.alloc is never freed (with --borrow-check)",
         "With --borrow-check a leak is an error rather than warning W0011. Free the pointer\n"
         "with mem.free, add `defer mem.free(p)` right after allocating, or use box[T]."},

        // ---- modules and the build (E02xx) ----
        {"E0126", "abstract-instance", "an object of a class with abstract methods is created",   // fix.py5:E0126
         "A method marked @abstractmethod is pure virtual: it has no body, so an object of its\n"
         "class (or of a subclass that does not implement it) cannot exist. Create an instance\n"
         "of a subclass that implements every abstract method."},
        {"E0127", "bad-override", "@override on a method that overrides nothing",
         "@override promises that a base class defines a method of the same name. Check the\n"
         "spelling, or remove the decorator."},
        {"E0128", "final-violation", "a @final method is overridden or a @final class is inherited",
         "@final on a method forbids overriding it in a subclass; @final on a class forbids\n"
         "deriving from it."},
        {"E0201", "module-not-found", "an imported module cannot be found",
         "Modules are looked up next to the importing file and in the -I search paths, as\n"
         "<name>.pycpp or <name>/__init__.pycpp."},
        {"E0202", "no-main", "the entry file has no main function",
         "The file passed to pycpp must define `def main() -> int:`."},
        {"E0203", "module-name-clash", "two modules would generate the same C++ files",
         "Two source files map to the same generated name. Rename one of them."},
        {"E0204", "cpp-compile-failed", "the generated C++ did not compile",
         "PyCPP did not detect a problem but the C++ compiler did. Re-run with --verbose to see\n"
         "the compiler output. If the PyCPP code is valid, this is a PyCPP bug."},
        {"E0205", "link-failed", "linking failed, or a C++ header is missing",
         "A function from a C/C++ library is used but the library is not linked, a library named\n"
         "in a `link \"name\"` line is not installed, or a `use <header>` names a header that is\n"
         "not installed. Link a library by adding `link \"name\"` to the file that uses it."},

        // ---- command line (E03xx) ----
        {"E0301", "bad-option", "an unknown or incomplete command-line option",
         "Run `pycpp --help` for the list of options."},
        {"E0302", "cannot-open", "an input file cannot be opened",
         "Check the path, and the directory pycpp is run from."},
        {"E0303", "no-compiler", "the selected C++ compiler is not available",
         "Install it, put it on PATH, or choose another one with --compiler."},

        // ---- warnings ----
        {"W0001", "unused", "a local variable is never used",
         "The variable is declared but never read. Remove it, or prefix its name with '_'\n"
         "(`_tmp`) to show that this is intentional."},
        {"W0002", "unreachable", "code after return, break, continue or raise",
         "Statements after a return/break/continue/raise in the same block can never run."},
        {"W0003", "missing-return", "a function can end without returning a value",
         "A function with a return type must return a value on every path. Falling off the end\n"
         "of a non-void function is undefined behaviour in C++. Paths that end in `raise`, or\n"
         "loops such as `while True:` that never finish, do not need a return."},
        {"W0004", "float-to-int", "a float value is stored in an integer",
         "The fractional part is lost: `x: int = 2.5` stores 2."},
        {"W0005", "mismatched-operands", "an operator is used on values of unrelated types",
         "For example `\"a\" + 1`. The C++ compiler is likely to reject it."},
        {"W0006", "no-member", "a member of self is used but not declared",
         "Declare members in __init__ with `self.name: type = value`."},
        {"W0007", "unknown-exception", "an except clause names an unknown exception type",
         "Use a built-in exception or define your own with `class MyError(Exception):`."},
        {"W0008", "division", "true division '/' where an integer is expected",
         "In PyCPP, as in Python, `/` always produces a float (`7 / 2` is 3.5). Storing that in\n"
         "an integer, using it as an index or passing it to an int parameter drops the\n"
         "fractional part. Use `//` for integer (floor) division. `x /= y` on an integer x is\n"
         "integer division in the generated C++."},
        {"W0009", "index-type", "a list index is not an integer",
         "List indices must be integers."},
        {"W0010", "extension", "the input file does not end in .pycpp",
         "PyCPP source files are named <name>.pycpp."},
        {"W0011", "memory-leak", "memory from mem.alloc may never be freed",
         "A pointer from mem.alloc is never freed, returned or handed over in this function.\n"
         "Free it with mem.free(p), write `defer mem.free(p)` right after allocating, or use\n"
         "box[T], which frees itself."},
         {"W0012", "ignored-result", "the result of a @nodiscard function is ignored",   // fix.py5:W0012
          "The function is marked @nodiscard because its result matters (an error code, a new\n"
          "value, ...). Use the result, or assign it to a name starting with '_' on purpose."},
         {"W0013", "deprecated", "a @deprecated function is called",
          "The function is marked @deprecated. Switch to its replacement; every call is reported."},
    };
    count = sizeof(table) / sizeof(table[0]);
    return table;
}

inline const CodeInfo* findCode(const std::string& key) {
    size_t n = 0;
    const CodeInfo* t = codeTable(n);
    for (size_t i = 0; i < n; ++i) {
        if (key.size() == std::strlen(t[i].code)) {
            bool same = true;
            for (size_t j = 0; j < key.size(); ++j)
                if (std::toupper(static_cast<unsigned char>(key[j])) != t[i].code[j]) { same = false; break; }
            if (same) return &t[i];
        }
        if (key == t[i].name) return &t[i];
    }
    return nullptr;
}

} // namespace pycpp
#endif
