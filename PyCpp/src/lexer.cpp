#include "../include/lexer.h"
#include "../include/cpp_keywords.h"
#include <cctype>
#include <unordered_map>

Lexer::Lexer(const std::string& source)
    : source(source), position(0), line(1), column(1) {
}

char Lexer::peek() {
    if (position >= source.length()) return '\0';
    return source[position];
}

char Lexer::advance() {
    if (position >= source.length()) return '\0';
    char c = source[position++];
    if (c == '\n') {
        line++;
        column = 1;
    }
    else {
        column++;
    }
    return c;
}

void Lexer::skipWhitespace() {
    while (std::isspace(static_cast<unsigned char>(peek())) && peek() != '\n') {
        advance();
    }
}

void Lexer::skipComment() {
    if (peek() == '#') {
        while (peek() != '\n' && peek() != '\0') {
            advance();
        }
    }
}

Token Lexer::readNumber() {
    std::string number;
    int start_line = line;
    int start_column = column;

        while (std::isdigit(static_cast<unsigned char>(peek())) ||
           (peek() == '_' && !number.empty() && position + 1 < source.length() &&
            std::isdigit(static_cast<unsigned char>(source[position + 1])))) {   // fix.py4:digit-sep
        if (peek() == '_') { advance(); continue; }   // 1_000_000
        number += advance();
    }

    // Octal literals: 0o17   (fix.py4:octal)
    if (number == "0" && (peek() == 'o' || peek() == 'O') && position + 1 < source.length() &&
        source[position + 1] >= '0' && source[position + 1] <= '7') {
        advance();
        std::string digits;
        while (peek() >= '0' && peek() <= '7') digits += advance();
        try {
            return Token(TokenType::NUMBER, std::to_string(std::stoull(digits, nullptr, 8)), start_line, start_column);
        }
        catch (const std::exception&) {
            return Token(TokenType::UNKNOWN, "integer literal '0o" + digits + "' is too large for 64 bits",
                         start_line, start_column);
        }
    }

    // Hexadecimal and binary literals are normalised to decimal text
    if (number == "0" && (peek() == 'x' || peek() == 'X')) {
        number += advance();
        while (std::isxdigit(static_cast<unsigned char>(peek()))) number += advance();
        if (number.size() <= 2) return Token(TokenType::UNKNOWN, number, start_line, start_column);
        // More than 16 hex digits cannot fit; the parser reports values above INT64_MAX
        const size_t digits = number.find_first_not_of('0', 2) == std::string::npos ? 0 : number.size() - number.find_first_not_of('0', 2);
        if (digits > 16) return Token(TokenType::UNKNOWN, "integer literal '" + number + "' is too large for 64 bits", start_line, start_column);
        return Token(TokenType::NUMBER, std::to_string(std::stoull(number, nullptr, 16)), start_line, start_column);
    }
    if (number == "0" && (peek() == 'b' || peek() == 'B') && position + 1 < source.length() &&
        (source[position + 1] == '0' || source[position + 1] == '1')) {
        advance();
        std::string bits;
        while (peek() == '0' || peek() == '1') bits += advance();
        const size_t first_one = bits.find('1');
        if (first_one != std::string::npos && bits.size() - first_one > 64)
            return Token(TokenType::UNKNOWN, "integer literal '0b" + bits + "' is too large for 64 bits", start_line, start_column);
        return Token(TokenType::NUMBER, std::to_string(std::stoull(bits, nullptr, 2)), start_line, start_column);
    }

    // Check for decimal point
    if (peek() == '.') {
        number += advance();
        while (std::isdigit(static_cast<unsigned char>(peek()))) {
            number += advance();
        }
    }

    // Exponent: 1e5, 2.5E-3
    if ((peek() == 'e' || peek() == 'E') && position + 1 < source.length()) {
        const char next = source[position + 1];
        const size_t digit_at = (next == '+' || next == '-') ? position + 2 : position + 1;
        if (digit_at < source.length() && std::isdigit(static_cast<unsigned char>(source[digit_at]))) {
            number += advance();
            if (next == '+' || next == '-') number += advance();
            while (std::isdigit(static_cast<unsigned char>(peek()))) number += advance();
        }
    }

    return Token(TokenType::NUMBER, number, start_line, start_column);
}

bool Lexer::atTripleQuote(size_t at) const {
    return at + 2 < source.size() && (source[at] == '"' || source[at] == '\'') &&
           source[at + 1] == source[at] && source[at + 2] == source[at];
}

// """...""" and '''...''', also r, f and rf forms. Line ends are kept (CRLF becomes LF).
// An f-string keeps its escapes for the parser; a raw one has its backslashes doubled so
// that the parser's unescaping gives them back.
Token Lexer::readTripleString(bool raw, bool fstring) {
    const int start_line = line;
    const int start_column = column;
    while (peek() != '"' && peek() != '\'') advance();   // prefix letters
    const char quote = peek();
    advance(); advance(); advance();
    std::string str;
    while (position < source.length()) {
        if (peek() == quote && atTripleQuote(position)) {
            advance(); advance(); advance();
            Token t(fstring ? TokenType::FSTRING : TokenType::STRING_LITERAL, str, start_line, start_column);
            t.triple = true;
            return t;
        }
        char c = advance();
        if (c == '\r' && peek() == '\n') continue;
        if (c != '\\' || position >= source.length()) { str += c; continue; }
        if (raw) {
            const char next = advance();
            str += fstring ? "\\\\" : "\\";
            if (fstring && next == '\\') str += "\\\\";
            else str += next;
            continue;
        }
        char next = advance();
        if (next == '\r' && peek() == '\n') next = advance();
        if (next == '\n') continue;            // a backslash joins two lines
        if (fstring) { str += '\\'; str += next; continue; }
        switch (next) {
        case 'n': str += '\n'; break;
        case 't': str += '\t'; break;
        case 'r': str += '\r'; break;
        case 'a': str += '\a'; break;
        case 'b': str += '\b'; break;
        case 'f': str += '\f'; break;
        case 'v': str += '\v'; break;
        case '\\': case '"': case '\'': str += next; break;
        default: str += '\\'; str += next; break;
        }
    }
    return Token(TokenType::UNKNOWN, "unterminated triple-quoted string", start_line, start_column);
}

Token Lexer::readString() {
    int start_line = line;
    int start_column = column;
    char quote = advance(); // Skip opening quote
    std::string str;

    while (peek() != quote && peek() != '\0' && peek() != '\n') {   // [diag-fix] strings end at the line end
        if (peek() == '\\') {
            advance(); // Skip backslash
            // Handle escape sequences
            switch (peek()) {
            case 'n': str += '\n'; break;
            case 't': str += '\t'; break;
            case 'r': str += '\r'; break;
            case '\\': str += '\\'; break;
            case '"': str += '"'; break;
            case '\'': str += '\''; break;
            case 'a': str += '\a'; break;   // fix.py5:escapes
            case 'b': str += '\b'; break;
            case 'f': str += '\f'; break;
            case 'v': str += '\v'; break;
            default: str += '\\'; str += peek(); break;
            }
            advance();
        }
        else {
            str += advance();
        }
    }

    if (peek() == quote) {
        advance(); // Skip closing quote
    }
    else {
        return Token(TokenType::UNKNOWN, "unterminated string literal", start_line, start_column);
    }

    return Token(TokenType::STRING_LITERAL, str, start_line, start_column);
}

// f"text {expr:spec} text": the raw text between the quotes is kept as it is written
// (escapes included). The parser splits it into literal parts and expressions, so that
// positions inside the f-string can be mapped back to the source.
Token Lexer::readFString() {
    const int start_line = line;
    const int start_column = column;
    advance();                    // 'f' or 'F'
    const char quote = advance(); // opening quote
    std::string raw;
    while (peek() != quote && peek() != '\0' && peek() != '\n') {
        if (peek() == '\\') {
            raw += advance();
            if (peek() != '\0' && peek() != '\n') raw += advance();
            continue;
        }
        raw += advance();
    }
    if (peek() != quote)
        return Token(TokenType::UNKNOWN, "unterminated string literal", start_line, start_column);
    advance();                    // closing quote
    return Token(TokenType::FSTRING, raw, start_line, start_column);
}

// r"C:\temp": no escape processing   (fix.py5:raw-string-def)
Token Lexer::readRawString() {
    const int start_line = line;
    const int start_column = column;
    advance();                     // r
    const char quote = advance();
    std::string str;
    while (peek() != quote && peek() != '\0' && peek() != '\n') {
        if (peek() == '\\') {
            str += advance();
            if (peek() != '\0' && peek() != '\n') str += advance();
        }
        else {
            str += advance();
        }
    }
    if (peek() != quote)
        return Token(TokenType::UNKNOWN, "unterminated string literal", start_line, start_column);
    advance();
    return Token(TokenType::STRING_LITERAL, str, start_line, start_column);
}

Token Lexer::readIdentifier() {
    std::string identifier;
    int start_line = line;
    int start_column = column;

    while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_') {
        identifier += advance();
    }

    // Enhanced keyword mapping with extensive Pythonic features
    static std::unordered_map<std::string, TokenType> keywords = {
        // Control flow
        {"def", TokenType::DEF},
        {"if", TokenType::IF},
        {"else", TokenType::ELSE},
        {"elif", TokenType::ELIF},
        {"while", TokenType::WHILE},
        {"for", TokenType::FOR},
        {"return", TokenType::RETURN},
        {"pass", TokenType::PASS},
        {"break", TokenType::BREAK},
        {"continue", TokenType::CONTINUE},
        {"yield", TokenType::YIELD},
        {"async", TokenType::ASYNC},
        {"await", TokenType::AWAIT},
        {"with", TokenType::WITH},

        // Types and classes
        {"class", TokenType::CLASS},
        {"struct", TokenType::STRUCT},
        {"import", TokenType::IMPORT},
        {"from", TokenType::FROM},
        {"as", TokenType::AS},
        {"in", TokenType::IN},
        {"is", TokenType::IS},
        {"use", TokenType::USE},
        {"template", TokenType::TEMPLATE},
        {"typename", TokenType::TYPENAME},
        {"constexpr", TokenType::CONSTEXPR},
        {"unsafe", TokenType::UNSAFE},
        {"lambda", TokenType::LAMBDA},
        {"defer", TokenType::DEFER},
        {"match", TokenType::MATCH},
        {"case", TokenType::CASE},

        // Boolean operators
        {"and", TokenType::AND},
        {"or", TokenType::OR},
        {"not", TokenType::NOT},

        // Literals
        {"True", TokenType::TRUE},
        {"False", TokenType::FALSE},
        {"None", TokenType::NONE},

        // Type keywords
        {"int", TokenType::INT},
        {"i32", TokenType::INT32},
        {"i64", TokenType::INT64},
        {"float", TokenType::FLOAT},
        {"f32", TokenType::FLOAT32},
        {"f64", TokenType::FLOAT64},
        {"double", TokenType::DOUBLE},
        {"bool", TokenType::BOOL},
        {"str", TokenType::STR},
        {"string", TokenType::STRING},
        {"char", TokenType::CHAR},
        {"void", TokenType::VOID},
        {"auto", TokenType::AUTO},
        {"NoneType", TokenType::NONE_TYPE},

        // Collection types
        {"list", TokenType::LIST},
        {"dict", TokenType::DICT},
        {"tuple", TokenType::TUPLE},
        {"set", TokenType::SET},
        {"vector", TokenType::VECTOR},
        // "map" lexes as the builtin map(f, xs); see MAP_FUNC below  [fix2]
        {"array", TokenType::ARRAY},

        // Built-in functions
        {"print", TokenType::PRINT},
        {"input", TokenType::INPUT},
        {"len", TokenType::LEN},
        {"range", TokenType::RANGE},
        {"enumerate", TokenType::ENUMERATE},
        {"zip", TokenType::ZIP},
        {"map", TokenType::MAP_FUNC},
        {"filter", TokenType::FILTER},
        {"reduce", TokenType::REDUCE},
        {"sorted", TokenType::SORTED},
        {"reversed", TokenType::REVERSED},
        {"min", TokenType::MIN},
        {"max", TokenType::MAX},
        {"sum", TokenType::SUM},
        {"abs", TokenType::ABS},
        {"round", TokenType::ROUND},
        {"pow", TokenType::POW},
        {"divmod", TokenType::DIVMOD},
        {"bin", TokenType::BIN},
        {"oct", TokenType::OCT},
        {"hex", TokenType::HEX},
        {"chr", TokenType::CHR},
        {"ord", TokenType::ORD},
        {"type", TokenType::TYPE_FUNC},
        {"isinstance", TokenType::ISINSTANCE},
        {"issubclass", TokenType::ISSUBCLASS},
        {"hasattr", TokenType::HASATTR},
        {"getattr", TokenType::GETATTR},
        {"setattr", TokenType::SETATTR},
        {"delattr", TokenType::DELATTR},
        {"property", TokenType::PROPERTY},
        {"staticmethod", TokenType::STATICMETHOD},
        {"classmethod", TokenType::CLASSMETHOD},

        // Type conversion functions
        {"int", TokenType::INT_FUNC},
        {"float", TokenType::FLOAT_FUNC},
        {"str", TokenType::STR_FUNC},
        {"bool", TokenType::BOOL_FUNC},
        {"list", TokenType::LIST_FUNC},
        {"dict", TokenType::DICT_FUNC},
        {"tuple", TokenType::TUPLE_FUNC},
        {"set", TokenType::SET_FUNC},

        // String methods
        {"format", TokenType::FORMAT},
        {"join", TokenType::JOIN},
        {"split", TokenType::SPLIT},
        {"strip", TokenType::STRIP},
        {"replace", TokenType::REPLACE},
        {"find", TokenType::FIND},
        {"startswith", TokenType::STARTSWITH},
        {"endswith", TokenType::ENDSWITH},
        {"lower", TokenType::LOWER},
        {"upper", TokenType::UPPER},
        {"capitalize", TokenType::CAPITALIZE},
        {"title", TokenType::TITLE},

        // File operations
        {"open", TokenType::OPEN},
        {"read", TokenType::READ},
        {"write", TokenType::WRITE},
        {"close", TokenType::CLOSE},
        {"seek", TokenType::SEEK},
        {"tell", TokenType::TELL},

        // Math functions
        {"math", TokenType::MATH},
        {"sqrt", TokenType::SQRT},
        {"sin", TokenType::SIN},
        {"cos", TokenType::COS},
        {"tan", TokenType::TAN},
        {"log", TokenType::LOG},
        {"log10", TokenType::LOG10},
        {"exp", TokenType::EXP},
        {"ceil", TokenType::CEIL},
        {"floor", TokenType::FLOOR},

        // Random functions
        {"random", TokenType::RANDOM},
        {"randint", TokenType::RANDINT},
        {"choice", TokenType::CHOICE},
        {"shuffle", TokenType::SHUFFLE},
        {"uniform", TokenType::UNIFORM},

        // System functions
        {"exit", TokenType::EXIT},
        {"quit", TokenType::QUIT},
        {"help", TokenType::HELP},
        {"dir", TokenType::DIR},
        {"vars", TokenType::VARS},
        {"locals", TokenType::LOCALS},
        {"globals", TokenType::GLOBALS},
        {"id", TokenType::ID},
        {"hash", TokenType::HASH},

        // Memory management
        {"del", TokenType::DEL},
        {"gc", TokenType::GC},
        {"malloc", TokenType::MALLOC},
        {"free", TokenType::FREE},

        // Exception handling
        {"try", TokenType::TRY},
        {"except", TokenType::EXCEPT},
        {"finally", TokenType::FINALLY},
        {"raise", TokenType::RAISE},
        {"assert", TokenType::ASSERT},

        // Advanced features
        {"global", TokenType::GLOBAL},
        {"nonlocal", TokenType::NONLOCAL},
        {"exec", TokenType::EXEC},
        {"eval", TokenType::EVAL},
        {"compile", TokenType::COMPILE},

        // Special methods
        {"__init__", TokenType::INIT},
        {"__str__", TokenType::STR_SPECIAL},
        {"__repr__", TokenType::REPR},
        {"__len__", TokenType::LEN_SPECIAL},
        {"__getitem__", TokenType::GETITEM},
        {"__setitem__", TokenType::SETITEM},
        {"__delitem__", TokenType::DELITEM},
        {"__iter__", TokenType::ITER},
        {"__next__", TokenType::NEXT},
        {"__call__", TokenType::CALL},
        {"__add__", TokenType::ADD_SPECIAL},
        {"__sub__", TokenType::SUB_SPECIAL},
        {"__mul__", TokenType::MUL_SPECIAL},
        {"__truediv__", TokenType::TRUEDIV_SPECIAL},
        {"__floordiv__", TokenType::FLOORDIV_SPECIAL},
        {"__mod__", TokenType::MOD_SPECIAL},
        {"__pow__", TokenType::POW_SPECIAL},
        {"__eq__", TokenType::EQ_SPECIAL},
        {"__ne__", TokenType::NE_SPECIAL},
        {"__lt__", TokenType::LT_SPECIAL},
        {"__le__", TokenType::LE_SPECIAL},
        {"__gt__", TokenType::GT_SPECIAL},
        {"__ge__", TokenType::GE_SPECIAL}
    };

    auto it = keywords.find(identifier);
    if (it != keywords.end()) {
        return Token(it->second, identifier, start_line, start_column);
    }

    // new, delete, default, switch, ... are ordinary names in PyCPP: `new_` in the C++
    return Token(TokenType::IDENTIFIER, pycpp::mangleKeyword(identifier), start_line, start_column);
}

Token Lexer::readOperator() {
    int start_line = line;
    int start_column = column;
    char c = advance();

    switch (c) {
    case '+':
        if (peek() == '=') {
            advance();
            return Token(TokenType::PLUS_EQUAL, "+=", start_line, start_column);
        }
        // (no '++' token: in PyCPP, a++b is a + (+b))
        return Token(TokenType::PLUS, "+", start_line, start_column);

    case '-':
        if (peek() == '=') {
            advance();
            return Token(TokenType::MINUS_EQUAL, "-=", start_line, start_column);
        }
        if (peek() == '>') {
            advance();
            return Token(TokenType::ARROW, "->", start_line, start_column);
        }
        // (no '--' token: in PyCPP, a--b is a - (-b))
        return Token(TokenType::MINUS, "-", start_line, start_column);

    case '*':
        if (peek() == '*') {
            advance();
            if (peek() == '=') {
                advance();
                return Token(TokenType::DOUBLE_STAR_EQUAL, "**=", start_line, start_column);
            }
            return Token(TokenType::DOUBLE_STAR, "**", start_line, start_column);
        }
        if (peek() == '=') {
            advance();
            return Token(TokenType::STAR_EQUAL, "*=", start_line, start_column);
        }
        return Token(TokenType::STAR, "*", start_line, start_column);

    case '/':
        if (peek() == '/') {
            advance();
            if (peek() == '=') {
                advance();
                return Token(TokenType::FLOOR_DIVIDE_EQUAL, "//=", start_line, start_column);
            }
            return Token(TokenType::FLOOR_DIVIDE, "//", start_line, start_column);
        }
        if (peek() == '=') {
            advance();
            return Token(TokenType::SLASH_EQUAL, "/=", start_line, start_column);
        }
        return Token(TokenType::SLASH, "/", start_line, start_column);

    case '%':
        if (peek() == '=') {
            advance();
            return Token(TokenType::MODULO_EQUAL, "%=", start_line, start_column);
        }
        return Token(TokenType::PERCENT, "%", start_line, start_column);

    case '&':
        if (peek() == '=') {
            advance();
            return Token(TokenType::BITWISE_AND_EQUAL, "&=", start_line, start_column);
        }
        return Token(TokenType::BITWISE_AND, "&", start_line, start_column);

    case '|':
        if (peek() == '=') {
            advance();
            return Token(TokenType::BITWISE_OR_EQUAL, "|=", start_line, start_column);
        }
        return Token(TokenType::BITWISE_OR, "|", start_line, start_column);

    case '^':
        if (peek() == '=') {
            advance();
            return Token(TokenType::BITWISE_XOR_EQUAL, "^=", start_line, start_column);
        }
        return Token(TokenType::BITWISE_XOR, "^", start_line, start_column);

    case '<':
        if (peek() == '<') {
            advance();
            if (peek() == '=') {
                advance();
                return Token(TokenType::LEFT_SHIFT_EQUAL, "<<=", start_line, start_column);
            }
            return Token(TokenType::LEFT_SHIFT, "<<", start_line, start_column);
        }
        if (peek() == '=') {
            advance();
            return Token(TokenType::LESS_EQUAL, "<=", start_line, start_column);
        }

                // For use statements, read the entire library name as one token. Only right after
        // `use`: in `i<n` the '<' is a comparison and `n` must not be swallowed. [fix.py4:lt-gate]
        if (std::isalpha(static_cast<unsigned char>(peek())) && [&] {
                const size_t lt = position - 1;
                size_t line_start = lt == 0 ? std::string::npos : source.rfind('\n', lt - 1);
                line_start = line_start == std::string::npos ? 0 : line_start + 1;
                size_t a = line_start, b = lt;
                while (a < b && std::isspace(static_cast<unsigned char>(source[a]))) ++a;
                while (b > a && std::isspace(static_cast<unsigned char>(source[b - 1]))) --b;
                return source.compare(a, b - a, "use") == 0;
            }()) {
            std::string library;
            library += c; // Include the '<'

            // Read the library name
            while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_' || peek() == '/' || peek() == '.') {
                library += advance();
            }

            // Include the closing '>'
            if (peek() == '>') {
                library += advance();
                return Token(TokenType::LIBRARY_NAME, library, start_line, start_column);
            }
            else {
                // If no closing '>', return as LESS and let parser handle the error
                return Token(TokenType::LESS, "<", start_line, start_column);
            }
        }
        return Token(TokenType::LESS, "<", start_line, start_column);

    case '>':
        if (peek() == '>') {
            advance();
            if (peek() == '=') {
                advance();
                return Token(TokenType::RIGHT_SHIFT_EQUAL, ">>=", start_line, start_column);
            }
            return Token(TokenType::RIGHT_SHIFT, ">>", start_line, start_column);
        }
        if (peek() == '=') {
            advance();
            return Token(TokenType::GREATER_EQUAL, ">=", start_line, start_column);
        }
        return Token(TokenType::GREATER, ">", start_line, start_column);

    case '=':
        if (peek() == '=') {
            advance();
            return Token(TokenType::DOUBLE_EQUAL, "==", start_line, start_column);
        }
        return Token(TokenType::EQUAL, "=", start_line, start_column);

    case '!':
        if (peek() == '=') {
            advance();
            return Token(TokenType::NOT_EQUAL, "!=", start_line, start_column);
        }
        return Token(TokenType::NOT, "!", start_line, start_column);

    case ':':
        if (peek() == '=') {
            advance();
            return Token(TokenType::WALRUS, ":=", start_line, start_column);
        }
        return Token(TokenType::COLON, ":", start_line, start_column);

    case '.':
        if (peek() == '.' && position + 1 < source.length() && source[position + 1] == '.') {
            advance(); // second dot
            advance(); // third dot
            return Token(TokenType::ELLIPSIS, "...", start_line, start_column);
        }
        return Token(TokenType::DOT, ".", start_line, start_column);

    case '(': return Token(TokenType::LPAREN, "(", start_line, start_column);
    case ')': return Token(TokenType::RPAREN, ")", start_line, start_column);
    case '[': return Token(TokenType::LBRACKET, "[", start_line, start_column);
    case ']': return Token(TokenType::RBRACKET, "]", start_line, start_column);
    case '{': return Token(TokenType::LBRACE, "{", start_line, start_column);
    case '}': return Token(TokenType::RBRACE, "}", start_line, start_column);
    case ',': return Token(TokenType::COMMA, ",", start_line, start_column);
    case ';': return Token(TokenType::SEMICOLON, ";", start_line, start_column);

    default: return Token(TokenType::UNKNOWN, std::string(1, c), start_line, start_column);
    }
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> tokens;
    std::vector<int> indent_stack = { 0 }; // Track indentation levels
    bool at_line_start = true;
    int current_indent = 0;
    int bracket_depth = 0; // Inside (), [] or {} indentation is not significant

    while (position < source.length()) {
        // Handle line starts and indentation
        if (at_line_start) {
            // Measure the indentation BEFORE any whitespace is skipped. (Calling
            // skipWhitespace() first consumed the leading spaces, so every line
            // measured as indent 0 and no INDENT/DEDENT token was ever produced.)
            current_indent = 0;
            while (position < source.length() &&
                (source[position] == ' ' || source[position] == '\t' || source[position] == '\r')) {
                if (source[position] == ' ') {
                    current_indent++;
                }
                else if (source[position] == '\t') {
                    current_indent += 4; // Treat tabs as 4 spaces
                }
                // '\r' (CRLF files) is consumed but does not count as indentation
                advance();
            }

            // Blank line: emit a NEWLINE and stay at line start
            // (inside brackets lines are joined, so no NEWLINE is produced)
            if (peek() == '\n') {
                if (bracket_depth == 0) {
                    tokens.emplace_back(TokenType::NEWLINE, "\n", line, column);
                }
                advance();
                continue;
            }

            // Comment-only line: indentation is irrelevant, the trailing newline
            // is emitted as a blank line on the next iteration
            if (peek() == '#') {
                skipComment();
                continue;
            }

            // Reached end of input after whitespace only
            if (peek() == '\0') {
                break;
            }

            // Inside brackets a continuation line must not open or close a block
            if (bracket_depth > 0) {
                at_line_start = false;
                continue;
            }

            // Handle indentation changes
            int previous_indent = indent_stack.back();

            if (current_indent > previous_indent) {
                // Increased indentation
                indent_stack.push_back(current_indent);
                tokens.emplace_back(TokenType::INDENT, "", line, column);
            }
            else if (current_indent < previous_indent) {
                // Decreased indentation - generate DEDENT tokens
                while (indent_stack.back() > current_indent) {
                    indent_stack.pop_back();
                    tokens.emplace_back(TokenType::DEDENT, "", line, column);
                }

                if (indent_stack.back() != current_indent) {
                    // Indentation error - mismatched levels
                    tokens.emplace_back(TokenType::UNKNOWN, "inconsistent indentation: this line does not line up with any enclosing block", line, column);
                }
            }

            at_line_start = false;
        }

        // Skip whitespace (non-newline) within line
        skipWhitespace();

        // Skip comments
        if (peek() == '#') {
            skipComment();
            // After comment, we're at line start again
            at_line_start = true;
            continue;
        }

        char c = peek();
        if (c == '\0') break;

                // A backslash at the end of a line joins it with the next one   (fix.py4:line-continuation)
        if (c == '\\' && position + 1 < source.length() &&
            (source[position + 1] == '\n' ||
             (source[position + 1] == '\r' && position + 2 < source.length() && source[position + 2] == '\n'))) {
            advance();                       // the backslash
            if (peek() == '\r') advance();
            advance();                       // the newline: the next line continues this one
            continue;
        }

        const size_t count_before = tokens.size();
        // string prefixes: r, f, rf, fr
        size_t quote_at = position;
        bool raw = false, formatted = false;
        while (quote_at < source.length() && quote_at < position + 2) {
            const char p = static_cast<char>(std::tolower(static_cast<unsigned char>(source[quote_at])));
            if (p == 'r' && !raw) raw = true;
            else if (p == 'f' && !formatted) formatted = true;
            else break;
            ++quote_at;
        }
        const bool quoted = quote_at < source.length() && (source[quote_at] == '"' || source[quote_at] == '\'');
        if (quoted && atTripleQuote(quote_at)) {
            tokens.push_back(readTripleString(raw, formatted));
        }
        else if (quoted && raw && formatted) {   // rf"..."
            advance();                           // one prefix letter; readFString skips the other
            Token t = readFString();
            std::string doubled;
            for (char ch : t.value) { doubled += ch; if (ch == '\\') doubled += ch; }
            if (t.type == TokenType::FSTRING) t.value = doubled;
            t.column -= 1;
            tokens.push_back(t);
        }
        else if (std::isdigit(static_cast<unsigned char>(c))) {
            tokens.push_back(readNumber());
        }
        else if ((c == 'r' || c == 'R') && position + 1 < source.length() &&   // fix.py5:raw-string-dispatch
                 (source[position + 1] == '"' || source[position + 1] == '\'')) {
            tokens.push_back(readRawString());
        }
        else if ((c == 'f' || c == 'F') && position + 1 < source.length() &&
                 (source[position + 1] == '"' || source[position + 1] == '\'')) {
            tokens.push_back(readFString());
        }
        else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            tokens.push_back(readIdentifier());
        }
        else if (c == '"' || c == '\'') {
            tokens.push_back(readString());
        }
        else if (std::ispunct(static_cast<unsigned char>(c))) {
            tokens.push_back(readOperator());
            switch (tokens.back().type) {
            case TokenType::LPAREN:
            case TokenType::LBRACKET:
            case TokenType::LBRACE:
                bracket_depth++;
                break;
            case TokenType::RPAREN:
            case TokenType::RBRACKET:
            case TokenType::RBRACE:
                if (bracket_depth > 0) bracket_depth--;
                break;
            default:
                break;
            }
        }
        else if (c == '\n') {
            // A newline inside (), [] or {} continues the expression (implicit
            // line joining), so it is not a statement terminator.
            if (bracket_depth == 0) {
                tokens.emplace_back(TokenType::NEWLINE, "\n", line, column);
            }
            advance();
            at_line_start = true; // Next token will be at line start
        }
        else {
            tokens.emplace_back(TokenType::UNKNOWN, std::string(1, c), line, column);
            advance();
        }
        // The token just read ends where the lexer stands now
        if (tokens.size() == count_before + 1 && tokens.back().type != TokenType::NEWLINE) {
            tokens.back().end_line = line;
            tokens.back().end_column = column;
        }
    }

    // Generate DEDENT tokens for any remaining indentation levels
    while (indent_stack.size() > 1) {
        indent_stack.pop_back();
        tokens.emplace_back(TokenType::DEDENT, "", line, column);
    }

    tokens.emplace_back(TokenType::END_OF_FILE, "", line, column);

    // A string that is a whole statement is a docstring (or a block comment): drop it, so it
    // may appear anywhere, e.g. before super().__init__() or at the top of a module.
    std::vector<Token> kept;
    kept.reserve(tokens.size());
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].type == TokenType::STRING_LITERAL) {
            const bool starts = kept.empty() || kept.back().type == TokenType::NEWLINE ||
                                kept.back().type == TokenType::INDENT || kept.back().type == TokenType::DEDENT;
            const TokenType next = tokens[i + 1].type;
            // a lone string with nothing around it is an expression (an f-string field: {'a'})
            if (starts && (next == TokenType::NEWLINE || next == TokenType::DEDENT ||
                           (next == TokenType::END_OF_FILE && !kept.empty())))
                continue;
        }
        kept.push_back(tokens[i]);
    }
    return kept;
}