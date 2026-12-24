#include "../include/log.h"
#include "../include/code_generator.h"
#include "../include/diagnostics.h"
#include "../include/builtin_methods.h"
#include <climits>
#include <functional>
#include <iostream>
#include <sstream>
#include <unordered_set>
#include <fstream>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <stdexcept>

// ---- Class registry (inheritance across modules) ----
namespace {
struct ClassInfo { std::string base; std::set<std::string> members; std::map<std::string, Type*> types; /* [fix.py] */
                   bool has_del = false; /* defines __del__ */
                   std::map<std::string, Type*> returns; /* method -> declared return type */ };
std::map<std::string, Type*>& functionReturns() {   // module-level function -> declared return type
    static std::map<std::string, Type*> registry;
    return registry;
}
std::map<std::string, ClassInfo>& classRegistry() {
    static std::map<std::string, ClassInfo> registry;
    return registry;
}
std::map<std::string, std::vector<std::string>>& enumRegistry() {   // enum name -> its members
    static std::map<std::string, std::vector<std::string>> registry;
    return registry;
}
std::map<std::string, Expr*>& constantRegistry() {   // constexpr name -> its value
    static std::map<std::string, Expr*> registry;
    return registry;
}
// Can C++ evaluate this at compile time? Calls such as sqrt() or len(), strings and
// collections cannot: those constants become `inline const`.
bool isConstantExpression(Expr* e, int depth = 0) {
    if (!e || depth > 32) return false;
    if (dynamic_cast<IntLiteral*>(e) || dynamic_cast<FloatLiteral*>(e) || dynamic_cast<BoolLiteral*>(e)) return true;
    auto next = [&](Expr* x) { return isConstantExpression(x, depth + 1); };
    if (auto id = dynamic_cast<Identifier*>(e)) {
        auto it = constantRegistry().find(id->name);
        return it == constantRegistry().end() || next(it->second);   // unknown: a C++ constant
    }
    if (auto u = dynamic_cast<UnaryOp*>(e)) return u->op != "&" && u->op != "*" && next(u->operand.get());
    if (auto b = dynamic_cast<BinaryOp*>(e))
        return b->op != "**" && b->seq_op.empty() && next(b->left.get()) && next(b->right.get());
    if (auto t = dynamic_cast<TernaryOp*>(e))
        return next(t->condition.get()) && next(t->then_expr.get()) && next(t->else_expr.get());
    if (auto c = dynamic_cast<CallExpr*>(e)) {
        auto id = dynamic_cast<Identifier*>(c->callee.get());
        return id && !c->is_subscript && c->arguments.size() == 1 &&
               (id->name == "int" || id->name == "float" || id->name == "bool") && next(c->arguments[0].get());
    }
    return false;
}
std::set<std::string>& enumAliasRegistry() {   // enums in which two members share a value
    static std::set<std::string> registry;
    return registry;
}
std::string selfMemberAssigned(Stmt* stmt) {
    if (auto v = dynamic_cast<VarDecl*>(stmt))
        return v->var_name.rfind("self.", 0) == 0 ? v->var_name.substr(5) : "";
    if (auto es = dynamic_cast<ExprStmt*>(stmt))
        if (auto bin = dynamic_cast<BinaryOp*>(es->expr.get()); bin && bin->op == "=")
            if (auto m = dynamic_cast<MemberAccess*>(bin->left.get()))
                if (auto id = dynamic_cast<Identifier*>(m->object.get()); id && id->name == "self")
                    return m->member;
    return "";
}
}

void pycpp::registerClasses(Program* program) {
    // [fix.py] Also records the declared type of every member (and covers structs), so the
    // code generator can tell which member accesses go through a pointer and need '->'.
    for (auto& stmt : program->statements) {
        if (auto constant = dynamic_cast<ConstexprDef*>(stmt.get()))
            constantRegistry()[constant->name] = constant->value.get();
        if (auto en = dynamic_cast<EnumDef*>(stmt.get())) {
            enumRegistry()[en->name] = en->members;
            {   // aliased values would give a switch two identical labels
                std::set<long long> distinct(en->values.begin(), en->values.end());
                if (distinct.size() != en->values.size()) enumAliasRegistry().insert(en->name);
                else enumAliasRegistry().erase(en->name);
            }
            continue;
        }
        if (auto fn = dynamic_cast<FunctionDef*>(stmt.get()); fn && fn->return_type && fn->type_params.empty()) {
            // the same name in two modules: no type is known for it (rather than a wrong one)
            auto [it, inserted] = functionReturns().emplace(fn->name, fn->return_type.get());
            if (!inserted && it->second != fn->return_type.get()) it->second = nullptr;
            continue;
        }
        if (auto st = dynamic_cast<StructDef*>(stmt.get())) {
            ClassInfo& sinfo = classRegistry()[st->name];
            for (auto& m : st->methods) if (m->return_type) sinfo.returns[m->name] = m->return_type.get();
            for (auto& f : st->fields) {
                sinfo.members.insert(f->var_name);
                if (f->type) sinfo.types[f->var_name] = f->type.get();
            }
            continue;
        }
        auto cls = dynamic_cast<ClassDef*>(stmt.get());
        if (!cls) continue;
        ClassInfo& info = classRegistry()[cls->name];
        info.base = cls->base_class;
        for (auto& m : cls->methods) {
            if (m->name == "__del__") info.has_del = true;
            if (m->return_type) info.returns[m->name] = m->return_type.get();
        }
        for (auto& attr : cls->attributes) {
            std::string n = attr->var_name;
            if (n.rfind("self.", 0) == 0) n = n.substr(5);
            info.members.insert(n);
            if (attr->type) info.types[n] = attr->type.get();
        }
        for (auto& m : cls->methods) {
            if (m->name != "__init__") continue;
            for (auto& s : m->body) {
                std::string n = selfMemberAssigned(s.get());
                if (n.empty()) continue;
                info.members.insert(n);
                if (auto v = dynamic_cast<VarDecl*>(s.get()))
                    if (v->type && !info.types.count(n)) info.types[n] = v->type.get();
            }
        }
    }
}

// [fix.py] declared type of class/struct member `member`, searching base classes
Type* pycpp::memberType(const std::string& cls, const std::string& member) {
    auto& reg = classRegistry();
    std::string current = cls;
    for (int depth = 0; depth < 64; ++depth) {
        auto it = reg.find(current);
        if (it == reg.end()) return nullptr;
        auto found = it->second.types.find(member);
        if (found != it->second.types.end()) return found->second;
        if (it->second.base.empty()) return nullptr;
        current = it->second.base;
    }
    return nullptr;
}

Type* pycpp::methodReturnType(const std::string& cls, const std::string& method) {
    auto& reg = classRegistry();
    std::string current = cls;
    for (int depth = 0; depth < 64; ++depth) {
        auto it = reg.find(current);
        if (it == reg.end()) return nullptr;
        if (auto found = it->second.returns.find(method); found != it->second.returns.end()) return found->second;
        if (it->second.base.empty()) return nullptr;
        current = it->second.base;
    }
    return nullptr;
}

Type* pycpp::functionReturnType(const std::string& function) {
    auto it = functionReturns().find(function);
    return it == functionReturns().end() ? nullptr : it->second;
}

bool pycpp::isInheritedMember(const std::string& cls, const std::string& member) {
    auto& reg = classRegistry();
    auto it = reg.find(cls);
    for (int depth = 0; it != reg.end() && !it->second.base.empty() && depth < 64; ++depth) {
        it = reg.find(it->second.base);
        if (it != reg.end() && it->second.members.count(member)) return true;
    }
    return false;
}

bool& pycpp::lineDirectives() { static bool on = true; return on; }   // [fix2]

// A base class of `cls` (not `cls` itself) defines __del__, so it already carries the alive flag
static bool ancestorHasDel(const std::string& cls) {
    auto& reg = classRegistry();
    auto it = reg.find(cls);
    for (int depth = 0; it != reg.end() && !it->second.base.empty() && depth < 64; ++depth) {
        it = reg.find(it->second.base);
        if (it != reg.end() && it->second.has_del) return true;
    }
    return false;
}

bool pycpp::hasMember(const std::string& cls, const std::string& member) {
    auto& reg = classRegistry();
    auto it = reg.find(cls);
    for (int depth = 0; it != reg.end() && depth < 64; ++depth) {
        if (it->second.members.count(member)) return true;
        if (it->second.base.empty()) return false;
        it = reg.find(it->second.base);
    }
    return false;
}

void pycpp::resetClassRegistry() { classRegistry().clear(); enumRegistry().clear(); enumAliasRegistry().clear(); functionReturns().clear(); constantRegistry().clear(); }

bool pycpp::hasClass(const std::string& name) { return classRegistry().count(name) > 0; }

bool pycpp::isEnum(const std::string& name) { return enumRegistry().count(name) > 0; }

bool pycpp::enumHasAliases(const std::string& name) { return enumAliasRegistry().count(name) > 0; }

bool pycpp::hasSubclasses(const std::string& cls) {
    for (auto& entry : classRegistry()) if (entry.second.base == cls) return true;
    return false;
}

// IncludeAnalyzer class definition
class IncludeAnalyzer : public ASTVisitor {
private:
    IncludeManager& include_manager;

public:
    IncludeAnalyzer(IncludeManager& manager) : include_manager(manager) {}

    void visit(FunctionDef& node) override {
        // Analyze function return type and parameters
        if (node.return_type) {
            node.return_type->accept(*this);
        }
        for (auto& param : node.parameters) {
            if (param.type) {
                param.type->accept(*this);
            }
        }
        // Analyze function body
        for (auto& stmt : node.body) {
            stmt->accept(*this);
        }
    }

    void visit(ClassDef& node) override {
        // Analyze class attributes and methods
        for (auto& attr : node.attributes) {
            attr->accept(*this);
        }
        for (auto& method : node.methods) {
            method->accept(*this);
        }
    }

    void visit(VarDecl& node) override {
        // Analyze variable type and value
        if (node.type) {
            node.type->accept(*this);
        }
        if (node.value) {
            node.value->accept(*this);
        }
    }

    void visit(CallExpr& node) override {
        // Detect built-in function calls
        if (auto ident = dynamic_cast<Identifier*>(node.callee.get())) {
            std::string func_name = ident->name;

            if (func_name == "print" || func_name == "input") {
                include_manager.trackFeature("iostream");
                include_manager.trackFeature("string");
            }
            else if (func_name == "min" || func_name == "max" || func_name == "sorted" ||
                func_name == "reversed" || func_name == "enumerate" || func_name == "sort" ||
                func_name == "reverse" || func_name == "random_shuffle") {
                include_manager.trackFeature("algorithm");
            }
            else if (func_name == "abs" || func_name == "pow" || func_name == "round" ||
                func_name == "ceil" || func_name == "floor" || func_name == "sqrt" ||
                func_name == "sin" || func_name == "cos" || func_name == "tan" ||
                func_name == "log" || func_name == "log10" || func_name == "exp") {
                include_manager.trackFeature("cmath");
            }
            else if (func_name == "sum" || func_name == "accumulate") {
                include_manager.trackFeature("numeric");
            }
            else if (func_name == "vector" || func_name == "list" || func_name == "map" ||
                func_name == "set" || func_name == "tuple") {
                include_manager.trackFeature("vector");
                include_manager.trackFeature("map");
                include_manager.trackFeature("set");
                include_manager.trackFeature("tuple");
            }
            else if (func_name == "rand" || func_name == "randint" || func_name == "srand") {
                include_manager.trackFeature("cstdlib");
                include_manager.trackFeature("ctime");
            }
            else if (func_name == "bin" || func_name == "oct" || func_name == "hex") {
                include_manager.trackFeature("sstream");
                include_manager.trackFeature("iomanip");
            }
            else if (func_name == "malloc" || func_name == "free" || func_name == "mem.alloc" || func_name == "mem.free") {
                include_manager.trackFeature("cstdlib");
            }
        }

        // Analyze arguments
        for (auto& arg : node.arguments) {
            arg->accept(*this);
        }
    }

    void visit(BasicType& node) override {
        // Detect string type usage
        if (node.name == "str" || node.name == "std::string") {
            include_manager.trackFeature("string");
        }
        // Detect container types
        else if (node.name.find("vector") != std::string::npos ||
            node.name.find("std::vector") != std::string::npos) {
            include_manager.trackFeature("vector");
        }
        else if (node.name.find("map") != std::string::npos ||
            node.name.find("std::map") != std::string::npos) {
            include_manager.trackFeature("map");
        }
    }

    void visit(ListType& node) override {
        include_manager.trackFeature("vector");
        if (node.element_type) {
            node.element_type->accept(*this);
        }
    }

    void visit(DictType& node) override {
        include_manager.trackFeature("map");
        if (node.key_type) {
            node.key_type->accept(*this);
        }
        if (node.value_type) {
            node.value_type->accept(*this);
        }
    }

    void visit(StringLiteral& node) override {
        include_manager.trackFeature("string");
    }

    void visit(ChainedComparison& node) override {
        for (auto& operand : node.operands) if (operand) operand->accept(*this);
    }

    void visit(BinaryOp& node) override {
        // Detect compound operators that might need special handling
        if (node.op == "+=" || node.op == "-=" || node.op == "*=" || node.op == "/=") {
            include_manager.trackFeature("compound_ops");
        }

        // Analyze both sides
        if (node.left) node.left->accept(*this);
        if (node.right) node.right->accept(*this);
    }

    // Default implementations for other node types
    void visit(Program& node) override {}
    void visit(StructDef& node) override {}
    void visit(TemplateDef& node) override {}
    void visit(ConstexprDef& node) override {}
    void visit(ReturnStmt& node) override {
        if (node.value) node.value->accept(*this);
    }
    void visit(PassStmt& node) override {}
    void visit(BreakStmt& node) override {}
    void visit(ContinueStmt& node) override {}
    void visit(IfStmt& node) override {
        if (node.condition) node.condition->accept(*this);
        for (auto& stmt : node.then_branch) stmt->accept(*this);
        for (auto& pair : node.elif_branches) {
            if (pair.first) pair.first->accept(*this);
            for (auto& stmt : pair.second) stmt->accept(*this);
        }
        for (auto& stmt : node.else_branch) stmt->accept(*this);
    }
    void visit(WhileStmt& node) override {
        if (node.condition) node.condition->accept(*this);
        for (auto& stmt : node.body) stmt->accept(*this);
    }
    void visit(ForStmt& node) override {
        if (node.iterable) node.iterable->accept(*this);
        for (auto& stmt : node.body) stmt->accept(*this);
    }
    void visit(UnsafeBlock& node) override {
        for (auto& stmt : node.body) stmt->accept(*this);
    }
    void visit(ExprStmt& node) override {
        if (node.expr) node.expr->accept(*this);
    }
    void visit(Block& node) override {
        for (auto& stmt : node.statements) stmt->accept(*this);
    }
    void visit(IntLiteral& node) override {}
    void visit(FloatLiteral& node) override {}
    void visit(BoolLiteral& node) override {}
    void visit(NoneLiteral& node) override {}
    void visit(Identifier& node) override {}
    void visit(UnaryOp& node) override {
        if (node.operand) node.operand->accept(*this);
    }
    void visit(TernaryOp& node) override {
        if (node.condition) node.condition->accept(*this);
        if (node.then_expr) node.then_expr->accept(*this);
        if (node.else_expr) node.else_expr->accept(*this);
    }
    void visit(ListLiteral& node) override {
        for (auto& elem : node.elements) elem->accept(*this);
    }
    void visit(DictLiteral& node) override {
        for (auto& pair : node.items) {
            pair.first->accept(*this);
            pair.second->accept(*this);
        }
    }
    void visit(MemberAccess& node) override {
        if (node.object) node.object->accept(*this);
    }
    void visit(PointerType& node) override {
        if (node.base_type) node.base_type->accept(*this);
    }

    void visit(ImportStmt& node) override {
        // Track imported modules for header generation
        include_manager.trackManualInclude("\"" + node.leaf() + ".h\"");
    }

    void visit(UseStmt& node) override {}
    void visit(DeferStmt& n) override { for (auto& s : n.body) s->accept(*this); }
    void visit(MatchStmt& n) override {
        if (n.subject) n.subject->accept(*this);
        for (auto& c : n.cases) for (auto& s : c.body) s->accept(*this);
    }
};

// Operand of a chained comparison that can be evaluated twice without observable effect
// (so a < b < c may be emitted as (a < b) && (b < c), with no helper lambda).
static bool isPureOperand(Expr* e) {
    if (!e) return false;
    if (dynamic_cast<Identifier*>(e) || dynamic_cast<IntLiteral*>(e) ||
        dynamic_cast<FloatLiteral*>(e) || dynamic_cast<BoolLiteral*>(e)) return true;
    if (auto m = dynamic_cast<MemberAccess*>(e)) return isPureOperand(m->object.get());
    if (auto u = dynamic_cast<UnaryOp*>(e))
        return (u->op == "-" || u->op == "+") && isPureOperand(u->operand.get());
    return false;
}

// CodeGenerator implementation
// Marks a source blank line in the generated text (resolved in generateProgram).
static const char kBlankMarker = '\x01';

/* fix.py3:loop-flags */
// One entry per enclosing loop: "" for a plain loop, or the name of the flag that a `break`
// must set because the loop has an `else:` block (the else runs only when the flag stays false).
static std::vector<std::string>& loopFlags() { static std::vector<std::string> flags; return flags; }
struct LoopGuard {
    explicit LoopGuard(const std::string& flag) { loopFlags().push_back(flag); }
    ~LoopGuard() { loopFlags().pop_back(); }
};

/* fix.py2:helpers */
// name=value arguments: print(sep=","), enumerate(xs, start=1), max(xs, key=len)
static bool isKeywordArg(Expr* e) {
    auto b = dynamic_cast<BinaryOp*>(e);
    return b && b->op == "=" && dynamic_cast<Identifier*>(b->left.get());
}
// -3 (a minus applied to an integer literal)
static bool isNegativeIntLiteral(Expr* e) {
    if (auto lit = dynamic_cast<IntLiteral*>(e)) return lit->value < 0;
    if (auto u = dynamic_cast<UnaryOp*>(e)) return u->op == "-" && dynamic_cast<IntLiteral*>(u->operand.get());
    return false;
}

// Does the loop body rebind `name` (x = ..., x += ...)? A Python loop variable is rebound on
// every iteration, so a variable the body assigns to must be a copy: neither the hidden loop
// counter nor the list element itself.   (fix.py4:assigns-to-name)
static bool assignsToName(const std::vector<std::unique_ptr<Stmt>>& body, const std::string& name) {
    static const std::set<std::string> assign_ops = { "=", "+=", "-=", "*=", "/=", "//=", "%=", "**=",
                                                      "&=", "|=", "^=", "<<=", ">>=" };
    bool found = false;
    for (auto& st : body)
        pycpp::forEachExprInStmt(st.get(), [&](Expr* e) {
            if (found) return;
            auto b = dynamic_cast<BinaryOp*>(e);
            if (!b || !assign_ops.count(b->op)) return;
            auto id = dynamic_cast<Identifier*>(b->left.get());
            if (id && id->name == name) found = true;
        });
    return found;
}

static Expr* keywordValue(CallExpr* call, const char* name) {
    for (auto& a : call->arguments)
        if (auto b = dynamic_cast<BinaryOp*>(a.get()); b && b->op == "=")
            if (auto id = dynamic_cast<Identifier*>(b->left.get()); id && id->name == name) return b->right.get();
    return nullptr;
}
static Expr* argOrKeyword(CallExpr* call, size_t index, const char* name) {
    if (Expr* kw = keywordValue(call, name)) return kw;
    if (index < call->arguments.size() && !isKeywordArg(call->arguments[index].get())) return call->arguments[index].get();
    return nullptr;
}

// Text of a PyCPP string literal -> body of a C++ string literal.
static std::string cppEscape(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"':  out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        case '\r': out += "\\r"; break;
        default:
            if (c < 0x20 || c == 0x7f) {
                out += '\\';
                out += static_cast<char>('0' + ((c >> 6) & 7));
                out += static_cast<char>('0' + ((c >> 3) & 7));
                out += static_cast<char>('0' + (c & 7));
            }
            else {
                out += static_cast<char>(c);
            }
        }
    }
    return out;
}

// Exceptions the runtime provides (user classes may derive from them)
static bool isBuiltinExceptionName(const std::string& name) {
    static const std::set<std::string> names = {
        "Exception", "ArithmeticError", "ZeroDivisionError", "OverflowError",
        "LookupError", "IndexError", "KeyError", "ValueError", "TypeError", "RuntimeError"
    };
    return names.count(name) > 0;
}

// graphics.shapes (MemberAccess chain) -> "graphics.shapes"; "" if it is not a pure name chain
static std::string dottedName(Expr* e) {
    if (auto id = dynamic_cast<Identifier*>(e)) return id->name;
    if (auto m = dynamic_cast<MemberAccess*>(e)) {
        std::string base = dottedName(m->object.get());
        return base.empty() ? std::string() : base + "." + m->member;
    }
    return "";
}

// A list literal that is iterated needs a real container type: {"a", "b"} alone would
// be an initializer_list of C strings.
static std::string listLiteralPrefix(Expr* e) {
    auto list = dynamic_cast<ListLiteral*>(e);
    if (!list || !list->element_type.empty()) return "";   // pycpp::move_list<T>(...) is already a vector
    bool all_strings = !list->elements.empty();
    for (auto& el : list->elements)
        if (!dynamic_cast<StringLiteral*>(el.get()) && !dynamic_cast<FString*>(el.get())) all_strings = false;
    return all_strings ? "std::vector<std::string>" : "std::vector";
}

// True for `graphics`, `graphics.shapes` or an `as` alias, unless a local variable shadows it.
bool CodeGenerator::isModuleExpr(Expr* expr) {
    const std::string name = dottedName(expr);
    if (name.empty() || name == "self" || name == "this" || !imported_modules.count(name)) return false;
    return lookupVar(name.substr(0, name.find('.'))) == nullptr;
}

std::string CodeGenerator::moduleNamespaceOf(Expr* expr) {
    auto it = imported_modules.find(dottedName(expr));
    return it == imported_modules.end() ? std::string() : it->second;
}

CodeGenerator::CodeGenerator() : indent_level(0), current_function(nullptr), current_class(nullptr) {
    scopes.emplace_back(); // global scope
}

// ---- Scoped variable types ----

void CodeGenerator::useRuntime() {
    if (includes) includes->trackManualInclude("\"pycpp_runtime.h\"");
}

void CodeGenerator::pushScope() { scopes.emplace_back(); }

void CodeGenerator::popScope() {
    if (scopes.size() > 1) scopes.pop_back();
}

void CodeGenerator::declareVar(const std::string& name, Type* type) {
    scopes.back()[name] = type;
}

Type* CodeGenerator::lookupVar(const std::string& name) {
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) return found->second;
    }
    return nullptr;
}

// True when the expression is a variable declared as a pointer (*T), so that
// member access must use '->' instead of '.'.
// [fix.py] Type facts about an expression: pointer depth, class name, list element type.
CodeGenerator::TypeInfo CodeGenerator::typeInfoOf(Type* type) {
    TypeInfo info;
    if (!type) return info;
    Type* cur = type;
    while (auto p = dynamic_cast<PointerType*>(cur)) {
        info.ptr++;
        cur = p->base_type.get();
        if (!cur) return info;
    }
    if (auto weak = dynamic_cast<BasicType*>(cur); weak && weak->name == "weak" && weak->type_args.size() == 1) {
        info.known = true;
        info.cls = "weak";
        info.held = weak->type_args[0].get();
        return info;
    }
    // box[T] / shared[T] reach their object with '->', like a pointer
    if (auto smart = dynamic_cast<BasicType*>(cur);
        smart && (smart->name == "box" || smart->name == "shared") && smart->type_args.size() == 1) {
        TypeInfo inner = typeInfoOf(smart->type_args[0].get());
        if (inner.known) inner.ptr += info.ptr + 1;
        return inner;
    }
    info.known = true;
    if (auto basic = dynamic_cast<BasicType*>(cur)) info.cls = basic->name;
    else if (auto list = dynamic_cast<ListType*>(cur)) info.elem = list->element_type.get();
    else if (auto dict = dynamic_cast<DictType*>(cur)) info.value = dict->value_type.get();
    return info;
}

CodeGenerator::TypeInfo CodeGenerator::exprTypeInfo(Expr* expr) {
    TypeInfo none;
    if (!expr) return none;

    if (auto ident = dynamic_cast<Identifier*>(expr)) {
        if ((ident->name == "self" || ident->name == "this") && current_class) {
            TypeInfo self;
            self.known = true;
            self.ptr = 1;
            self.cls = current_class->name;
            return self;
        }
        return typeInfoOf(lookupVar(ident->name));
    }
    if (auto member = dynamic_cast<MemberAccess*>(expr)) {
        TypeInfo object = exprTypeInfo(member->object.get());
        if (!object.known || object.cls.empty()) return none;
        return typeInfoOf(pycpp::memberType(object.cls, member->member));
    }
    if (auto unary = dynamic_cast<UnaryOp*>(expr)) {
        TypeInfo inner = exprTypeInfo(unary->operand.get());
        if (!inner.known) return none;
        if (unary->op == "*" && inner.ptr > 0) { inner.ptr--; return inner; }   // *p
        if (unary->op == "&") { inner.ptr++; return inner; }                    // &x
        return none;
    }
    if (auto call = dynamic_cast<CallExpr*>(expr)) {
        if (call->is_subscript) {                                               // a[i]
            TypeInfo base = exprTypeInfo(call->callee.get());
            if (!base.known) return none;
            if (base.ptr > 0) { base.ptr--; return base; }
            if (base.elem) return typeInfoOf(base.elem);
            if (base.value) return typeInfoOf(base.value);   // d[k]
            return none;
        }
        // the result of a call: make().hp, max(enemies, key=...).hp, e.target().hp
        if (auto id = dynamic_cast<Identifier*>(call->callee.get())) {
            const bool builtin = !lookupVar(id->name) && !shadowed_builtins.count(id->name);
            if (builtin && (id->name == "box" || id->name == "shared") && call->type_args.size() == 1) {
                TypeInfo held = typeInfoOf(call->type_args[0].get());
                if (held.known) held.ptr++;
                return held;
            }
            if (builtin && id->name == "move" && call->arguments.size() == 1) return exprTypeInfo(call->arguments[0].get());
            if (id->name == "pycpp::borrow" && call->arguments.size() == 1) return exprTypeInfo(call->arguments[0].get());
            if (id->name == "pycpp::deref" && call->arguments.size() == 1) {
                TypeInfo inner = exprTypeInfo(call->arguments[0].get());
                if (inner.known && inner.ptr > 0) inner.ptr--;
                return inner;
            }
            if (builtin && (id->name == "max" || id->name == "min") && !call->arguments.empty() &&
                !isKeywordArg(call->arguments[0].get())) {
                size_t positional = 0;
                for (auto& a : call->arguments) if (!isKeywordArg(a.get())) ++positional;
                TypeInfo first = exprTypeInfo(call->arguments[0].get());
                if (positional == 1 && first.known && first.ptr == 0 && first.elem) return typeInfoOf(first.elem);
                return positional > 1 ? first : none;
            }
            if (!lookupVar(id->name)) {
                if (Type* ret = pycpp::functionReturnType(id->name)) return typeInfoOf(ret);
                if (pycpp::hasClass(id->name)) {   // Enemy(...): an Enemy value
                    TypeInfo value;
                    value.known = true;
                    value.cls = id->name;
                    return value;
                }
            }
            return none;
        }
        if (auto m = dynamic_cast<MemberAccess*>(call->callee.get())) {
            TypeInfo object = exprTypeInfo(m->object.get());
            if (auto self = dynamic_cast<Identifier*>(m->object.get()); self && self->name == "self" && current_class) {
                object.known = true;
                object.ptr = 1;
                object.cls = current_class->name;
            }
            if (!object.known) return none;
            if (object.cls == "weak" && object.held && m->member == "lock") {   // w.lock(): a shared[T]
                TypeInfo held = typeInfoOf(object.held);
                if (held.known) held.ptr++;
                return held;
            }
            if (object.ptr <= 1 && !object.cls.empty())
                if (Type* ret = pycpp::methodReturnType(object.cls, m->member)) return typeInfoOf(ret);
        }
        return none;
    }
    return none;
}

// True when the expression is a pointer, so member access must use '->' instead of '.'.
// Works for variables, self, chained members (a.next.next), *p, &x and list elements.
bool CodeGenerator::isPointerExpr(Expr* expr) {
    TypeInfo info = exprTypeInfo(expr);
    return info.known && info.ptr > 0;
}

// Operand of '.', '->' or '[': (*p).x, (a + b).x need their parentheses back,
// because the parser drops them.
void CodeGenerator::generateObjectOperand(Expr* expr) {
    const bool wrap = dynamic_cast<UnaryOp*>(expr) || dynamic_cast<BinaryOp*>(expr) ||
                      dynamic_cast<TernaryOp*>(expr);
    if (wrap) output << "(";
    generateExpression(expr);
    if (wrap) output << ")";
}

// Render an expression to a string without touching the main output.
std::string CodeGenerator::exprToString(Expr* expr) {
    std::ostringstream saved;
    saved.swap(output);
    generateExpression(expr);
    std::string result = output.str();
    output.swap(saved);
    return result;
}

// The enum type of an expression (Direction.UP, a variable declared as Direction), or "".
std::string CodeGenerator::enumTypeOf(Expr* e) {
    if (auto m = dynamic_cast<MemberAccess*>(e)) {
        auto id = dynamic_cast<Identifier*>(m->object.get());
        if (id && pycpp::isEnum(id->name) && !lookupVar(id->name)) return id->name;
    }
    const TypeInfo info = exprTypeInfo(e);
    if (info.known && info.ptr == 0 && pycpp::isEnum(info.cls)) return info.cls;
    return "";
}

// A C++ type the analyzer spelled out: its dicts are `std::map<...>` there, PyCPP's
// pycpp::dict in generated code.
std::string CodeGenerator::cppTypeText(const std::string& type) {
    std::string out = type;
    if (out.find("std::unique_ptr<") != std::string::npos || out.find("std::shared_ptr<") != std::string::npos ||
        out.find("std::weak_ptr<") != std::string::npos)
        require("memory");
    for (size_t at = out.find("std::map<"); at != std::string::npos; at = out.find("std::map<", at)) {
        out.replace(at, 9, "pycpp::dict<");
        useRuntime();
    }
    return out;
}

// An expression something iterates over: a string literal becomes a std::string (iterating
// a C++ string literal would also visit its terminating '\0'), a list literal a std::vector.
void CodeGenerator::generateIterable(Expr* e) {
    if (e->iterates_str) {   // for ch in s: each item is a 1-character str
        useRuntime();
        require("string");
        output << "pycpp::chars(";
        generateExpression(e);
        output << ")";
        return;
    }
    if (auto id = dynamic_cast<Identifier*>(e); id && pycpp::isEnum(id->name) && !lookupVar(id->name)) {
        output << "pycpp_enum_members(" << id->name << "{})";   // for d in Direction
        return;
    }
    if (dynamic_cast<StringLiteral*>(e) || dynamic_cast<FString*>(e)) {
        require("string");
        output << "std::string(";
        generateExpression(e);
        output << ")";
        return;
    }
    output << listLiteralPrefix(e);
    generateExpression(e);
}

std::string CodeGenerator::iterableToString(Expr* e) {
    std::ostringstream saved;
    saved.swap(output);
    generateIterable(e);
    std::string result = output.str();
    output.swap(saved);
    return result;
}

// start, stop, step, flags for pycpp::slice / slice_assign. Missing parts are passed as 0
// with their bit cleared in flags (1: has start, 2: has stop); a missing step is 1.
void CodeGenerator::generateSliceBounds(SliceExpr* slice) {
    output << "static_cast<long long>(";
    if (slice->start) generateExpression(slice->start.get()); else output << "0";
    output << "), static_cast<long long>(";
    if (slice->stop) generateExpression(slice->stop.get()); else output << "0";
    output << "), static_cast<long long>(";
    if (slice->step) generateExpression(slice->step.get()); else output << "1";
    output << "), " << ((slice->start ? 1 : 0) | (slice->stop ? 2 : 0));
}

bool CodeGenerator::usesSelf(Expr* expr) {
    if (!expr) return false;
    if (auto ident = dynamic_cast<Identifier*>(expr)) return ident->name == "self";
    if (auto bin = dynamic_cast<BinaryOp*>(expr)) return usesSelf(bin->left.get()) || usesSelf(bin->right.get());
    if (auto un = dynamic_cast<UnaryOp*>(expr)) return usesSelf(un->operand.get());
    if (auto mem = dynamic_cast<MemberAccess*>(expr)) return usesSelf(mem->object.get());
    if (auto tern = dynamic_cast<TernaryOp*>(expr)) {
        return usesSelf(tern->condition.get()) || usesSelf(tern->then_expr.get()) || usesSelf(tern->else_expr.get());
    }
    if (auto call = dynamic_cast<CallExpr*>(expr)) {
        if (usesSelf(call->callee.get())) return true;
        for (auto& arg : call->arguments) if (usesSelf(arg.get())) return true;
        return false;
    }
    if (auto list = dynamic_cast<ListLiteral*>(expr)) {
        for (auto& e : list->elements) if (usesSelf(e.get())) return true;
        return false;
    }
    if (auto dict = dynamic_cast<DictLiteral*>(expr)) {
        for (auto& kv : dict->items) if (usesSelf(kv.first.get()) || usesSelf(kv.second.get())) return true;
        return false;
    }
    if (auto fs = dynamic_cast<FString*>(expr)) {
        for (auto& part : fs->parts) if (usesSelf(part.expr.get()) || usesSelf(part.spec_expr.get())) return true;
        return false;
    }
    if (auto lambda = dynamic_cast<Lambda*>(expr)) return usesSelf(lambda->body.get());
    if (auto tuple = dynamic_cast<TupleLiteral*>(expr)) {
        for (auto& e : tuple->elements) if (usesSelf(e.get())) return true;
        return false;
    }
    if (auto comp = dynamic_cast<Comprehension*>(expr)) {
        if (usesSelf(comp->element.get()) || usesSelf(comp->value.get())) return true;
        for (auto& c : comp->clauses) {
            if (usesSelf(c.iterable.get())) return true;
            for (auto& cond : c.conditions) if (usesSelf(cond.get())) return true;
        }
        return false;
    }
    return false;
}

// Shortest text that reads back as the same double, always with a '.' or exponent
// so that 10.0 stays a floating-point literal in C++.
std::string CodeGenerator::formatDouble(double value) {
    std::ostringstream text;
    for (int precision = 1; precision <= 17; ++precision) {
        text.str("");
        text.precision(precision);
        text << value;
        if (std::stod(text.str()) == value) break;
    }
    std::string result = text.str();
    // 40.0 reads better than 4e+01: plain notation for ordinary magnitudes
    if (result.find_first_of("eE") != std::string::npos && std::isfinite(value) &&
        std::fabs(value) >= 1e-4 && std::fabs(value) < 1e16) {
        for (int decimals = 1; decimals <= 17; ++decimals) {
            std::ostringstream fixed;
            fixed << std::fixed;
            fixed.precision(decimals);
            fixed << value;
            if (std::stod(fixed.str()) == value) { result = fixed.str(); break; }
        }
    }
    if (result.find_first_of(".eEn") == std::string::npos) result += ".0"; // 'n' = nan/inf
    return result;
}

void CodeGenerator::generateTemplateHeader(const std::vector<std::string>& params) {
    if (params.empty()) return;
    output << getIndent() << "template <";
    for (size_t i = 0; i < params.size(); ++i) {
        if (i > 0) output << ", ";
        output << "typename " << params[i];
    }
    output << ">\n";
}

// Deep copy of a type tree.
static std::unique_ptr<Type> cloneType(Type* type) {
    if (!type) return nullptr;
    std::unique_ptr<Type> copy;
    if (auto basic = dynamic_cast<BasicType*>(type)) {
        auto t = std::make_unique<BasicType>();
        for (auto& arg : basic->type_args) t->type_args.push_back(cloneType(arg.get()));
        copy = std::move(t);
    }
    else if (auto ptr = dynamic_cast<PointerType*>(type)) {
        auto t = std::make_unique<PointerType>();
        t->base_type = cloneType(ptr->base_type.get());
        copy = std::move(t);
    }
    else if (auto list = dynamic_cast<ListType*>(type)) {
        auto t = std::make_unique<ListType>();
        t->element_type = cloneType(list->element_type.get());
        copy = std::move(t);
    }
    else if (auto dict = dynamic_cast<DictType*>(type)) {
        auto t = std::make_unique<DictType>();
        t->key_type = cloneType(dict->key_type.get());
        t->value_type = cloneType(dict->value_type.get());
        copy = std::move(t);
    }
    else {
        return nullptr;
    }
    copy->name = type->name;
    copy->is_const = type->is_const;
    copy->is_reference = type->is_reference;
    copy->line = type->line;
    copy->column = type->column;
    return copy;
}

std::string CodeGenerator::generate(std::unique_ptr<Program>& program, IncludeManager& include_manager) {
    output.str(""); // Clear any existing content
    header_mode = false;
    generateProgram(program.get(), include_manager);
    return output.str();
}

std::string CodeGenerator::generateHeader(std::unique_ptr<Program>& program, IncludeManager& include_manager,
    const std::string& guard_name) {
    output.str("");
    header_mode = true;
    output << "#ifndef " << guard_name << "\n";
    output << "#define " << guard_name << "\n\n";
    generateProgram(program.get(), include_manager);
    output << "\n#endif // " << guard_name << "\n";
    return output.str();
}

void CodeGenerator::indent() {
    indent_level++;
}

void CodeGenerator::dedent() {
    if (indent_level > 0) indent_level--;
}

std::string CodeGenerator::getIndent() {
    return std::string(indent_level * 4, ' '); // 4 spaces per indent
}

void CodeGenerator::analyzeProgramForIncludes(Program* program, IncludeManager& include_manager) {
    IncludeAnalyzer analyzer(include_manager);
    for (auto& stmt : program->statements) {
        stmt->accept(analyzer);
    }
}

void CodeGenerator::generateProgram(Program* program, IncludeManager& include_manager) {
    includes = &include_manager;
    // FIRST: Analyze the program to detect required features
    analyzeProgramForIncludes(program, include_manager);

    // Remember imported module names and the headers they need
    std::vector<std::string> import_includes;
    imported_modules.clear();
    shadowed_builtins.clear();
    builtin_named_globals.clear();
    for (auto& stmt : program->statements) {
        if (auto global = dynamic_cast<VarDecl*>(stmt.get()); global && pycpp::isBuiltinFunctionName(global->var_name))
            builtin_named_globals.insert(global->var_name);   // log: list[str] = [] (would clash with ::log)
        if (auto func = dynamic_cast<FunctionDef*>(stmt.get()))
            if (pycpp::isBuiltinFunctionName(func->name)) shadowed_builtins.insert(func->name);
        if (auto from_import = dynamic_cast<ImportStmt*>(stmt.get()))
            if (from_import->is_from)
                for (const auto& name : from_import->imports)
                    if (pycpp::isBuiltinFunctionName(name)) shadowed_builtins.insert(name);
    }
    for (auto& stmt : program->statements) {
        if (auto use_stmt = dynamic_cast<UseStmt*>(stmt.get())) {
            // `use <cmath>` is a request for that C++ header
            include_manager.trackManualInclude("<" + use_stmt->library + ">");
        }
        if (auto import_stmt = dynamic_cast<ImportStmt*>(stmt.get())) {
            import_includes.push_back("\"" + import_stmt->leaf() + ".h\"");   // graphics.shapes -> "shapes.h"
            if (!import_stmt->is_from) {
                if (!import_stmt->alias.empty()) {
                    imported_modules[import_stmt->alias] = import_stmt->ns();
                }
                else {
                    // import a.b.c makes a, a.b and a.b.c valid module references
                    std::string prefix;
                    std::istringstream parts(import_stmt->module);
                    for (std::string seg; std::getline(parts, seg, '.');) {
                        prefix += (prefix.empty() ? "" : ".") + seg;
                        if (prefix == import_stmt->module) imported_modules[prefix] = import_stmt->ns();
                        else imported_modules.emplace(prefix, std::string());   // package prefix: no namespace of its own
                    }
                }
            }
        }
    }

    // Generate the body FIRST, so that features discovered while generating it
    // (for example std::move needing <utility>) are known when includes are written.
    std::string prefix = output.str(); // include guard in header mode
    output.str("");

    // Every module lives in its own namespace, so two modules can define the same name.
    // `from m import x` becomes a using-declaration; main() stays global.
    std::vector<Stmt*> global_funcs;
    if (!module_namespace.empty()) {
        output << "namespace " << module_namespace << " {\n";
        for (auto& stmt : program->statements) {
            auto from_import = dynamic_cast<ImportStmt*>(stmt.get());
            if (!from_import || !from_import->is_from) continue;
            if (header_mode && from_import->cyclic) continue;   // the other header is only half included here
            for (const auto& name : from_import->imports)
                output << "using " << from_import->ns() << "::" << name << ";\n";
        }
        output << "\n";
    }

    for (auto& stmt : program->statements) {
        Stmt* node = stmt.get();

        if (header_mode) {
            if (auto func = dynamic_cast<FunctionDef*>(node)) {
                if (!func->type_params.empty()) {
                    func->accept(*this);          // templates must be fully visible in the header
                    output << "\n";
                }
                else if (func->name != "main") {
                    generatePrototype(func);      // everything else is declared only
                }
            }
            else if (dynamic_cast<ClassDef*>(node) || dynamic_cast<StructDef*>(node) ||
                dynamic_cast<TemplateDef*>(node) || dynamic_cast<ConstexprDef*>(node) ||
                dynamic_cast<EnumDef*>(node)) {
                node->accept(*this);
                output << "\n";
            }
            else if (auto var = dynamic_cast<VarDecl*>(node)) {
                output << "extern ";
                generateType(var->type.get());
                output << " " << var->var_name << ";\n";
            }
        }
        else {
            // Source file: classes, structs, templates and constants live in the header
            if (dynamic_cast<ClassDef*>(node) || dynamic_cast<StructDef*>(node) ||
                dynamic_cast<TemplateDef*>(node) || dynamic_cast<ConstexprDef*>(node) ||
                dynamic_cast<EnumDef*>(node)) {
                continue;
            }
            if (auto func = dynamic_cast<FunctionDef*>(node)) {
                if (!func->type_params.empty()) continue; // generic functions live in the header
                if (func->name == "main") { global_funcs.push_back(node); continue; }
            }
            node->accept(*this);
            output << "\n";
        }
    }

    if (!module_namespace.empty()) output << "}\n\n";
    if (!global_funcs.empty()) {
        // main() cannot live in a namespace: let it see the names of its own module
        if (!module_namespace.empty()) output << "using namespace " << module_namespace << ";\n\n";
        for (Stmt* global : global_funcs) {
            global->accept(*this);
            output << "\n";
        }
    }

    std::string body = output.str();

    // Resolve blank-line markers
    {
        std::vector<std::string> lines;
        std::istringstream in(body);
        for (std::string line; std::getline(in, line);) lines.push_back(line);

        auto trimmed = [](const std::string& text) {
            size_t first = text.find_first_not_of(" \t");
            return first == std::string::npos ? std::string() : text.substr(first);
        };

        std::string resolved;
        std::string previous; // previous non-marker line, trimmed
        for (size_t i = 0; i < lines.size(); ++i) {
            if (!lines[i].empty() && lines[i][0] == kBlankMarker) {
                std::string next;
                for (size_t j = i + 1; j < lines.size(); ++j) {
                    if (lines[j].empty() || lines[j][0] != kBlankMarker) { next = trimmed(lines[j]); break; }
                }
                bool after_open = !previous.empty() && previous.back() == '{';
                bool before_close = !next.empty() && next[0] == '}';
                if (!after_open && !before_close) resolved += "\n";
                continue;
            }
            resolved += lines[i] + "\n";
            previous = trimmed(lines[i]);
        }
        body = resolved;
    }
    output.str("");

    if (needs_utility) include_manager.trackFeature("utility");

    // Headers follow from what was actually emitted, so the include list and the
    // code can never disagree (range() expands to std::vector, min() to std::min, ...).
    static const std::vector<std::pair<std::string, std::string>> emitted_to_header = {
        {"std::cout", "iostream"}, {"std::cin", "iostream"}, {"std::flush", "iostream"},
        {"std::ostream", "iostream"},
        {"std::string", "string"}, {"std::to_string", "string"}, {"std::stoi", "string"},
        {"std::stof", "string"}, {"std::getline", "string"},
        {"std::vector", "vector"}, {"std::map", "map"}, {"std::set", "set"},
        {"std::tuple", "tuple"}, {"std::make_tuple", "tuple"},
        {"std::stringstream", "sstream"}, {"std::hex", "iomanip"}, {"std::oct", "iomanip"},
        {"std::min", "algorithm"}, {"std::max", "algorithm"}, {"std::sort", "algorithm"},
        {"std::reverse", "algorithm"}, {"std::min_element", "algorithm"}, {"std::max_element", "algorithm"},
        {"std::accumulate", "numeric"}, {"std::decay_t", "type_traits"},
        {"std::shuffle", "algorithm"}, {"std::mt19937", "random"}, {"std::random_device", "random"},
        {"std::sqrt", "cmath"}, {"std::pow", "cmath"}, {"std::abs", "cmath"}, {"std::round", "cmath"},
        {"std::sin", "cmath"}, {"std::cos", "cmath"}, {"std::tan", "cmath"}, {"std::log", "cmath"},
        {"std::log10", "cmath"}, {"std::exp", "cmath"}, {"std::ceil", "cmath"}, {"std::floor", "cmath"},
        {"std::pair", "utility"}, {"std::make_pair", "utility"},
        {"std::function", "functional"}, {"std::unique_ptr", "memory"}, {"std::make_unique", "memory"},
        {"std::shared_ptr", "memory"}, {"std::make_shared", "memory"},
        {"int8_t", "cstdint"}, {"int16_t", "cstdint"}, {"int32_t", "cstdint"}, {"int64_t", "cstdint"},
    };
    for (const auto& entry : emitted_to_header) {
        if (body.find(entry.first) != std::string::npos) include_manager.trackFeature(entry.second);
    }

    output << prefix;

    // Generate includes from include manager
    auto includes = include_manager.getRequiredIncludes();
    for (const auto& include : includes) {
        // Generated headers sit next to their .cpp file, so a quoted local include is
        // reduced to its bare filename. This covers both path separators, e.g.
        // "C:\Users\...\temp\test_output.h" and "src/temp/test_output.h".
        std::string include_stmt = include;
        if (!include.empty() && include[0] == '"' && include.find_first_of("\\/") != std::string::npos) {
            size_t last_slash = include.find_last_of("\\/");
            size_t end_quote = include.find_last_of('"');
            if (last_slash != std::string::npos && end_quote != std::string::npos) {
                std::string filename = include.substr(last_slash + 1, end_quote - last_slash - 1);
                include_stmt = "\"" + filename + "\"";
            }
        }
        output << "#include " << include_stmt << "\n";
    }

    // Headers of imported PyCPP modules
    for (const auto& include : import_includes) {
        if (include_manager.isHeaderIncluded(include)) continue;  // already emitted above
        output << "#include " << include << "\n";
    }

    output << "\n" << body;
}

// Blank lines between statements in the source are kept in the output. A marker line
// is emitted here and resolved in generateProgram, where markers that would land right
// after an opening brace or before a closing one are dropped.

void CodeGenerator::generateStatement(Stmt* stmt) {
    if (stmt->line > 0 && last_statement_line > 0 && stmt->line > last_statement_line + 1) {
        output << kBlankMarker << "\n";
    }
    // Advance first so that nested statements measure their gap from this one's header
    if (stmt->line > last_statement_line) last_statement_line = stmt->line;
    if (pycpp::lineDirectives() && stmt->line > 0 && !pycpp::source().name.empty())   // [fix2]
        output << "#line " << stmt->line << " \"" << cppEscape(pycpp::source().name) << "\"\n";
    stmt->accept(*this);
}

// Parameter list for a definition or prototype. Default values may appear only once
// in C++, so a free function's definition (in the .cpp) omits the ones its prototype has.
void CodeGenerator::generateParameters(FunctionDef* func, bool include_defaults) {
    bool first_param = true;
    for (const auto& param : func->parameters) {
        // 'self' is implicit in C++ member functions
        if (param.name == "self" && current_class) continue;

        if (!first_param) output << ", ";
        first_param = false;

        generateType(param.type.get());
        output << " " << param.name;

        if ((param.variadic || param.kwvariadic) && !param.default_value && include_defaults) output << " = {}";   /* fix.py3:va-default */
        if (param.default_value && include_defaults) {
            output << " = ";
            generateExpression(param.default_value.get());
        }
    }
}

// async def f(args) -> T:   becomes
//     pycpp::Task<T> f(args) { return pycpp::spawn_task<T>([=]() mutable -> T { body }); }
// The call starts the body on its own thread; `await` waits for it. Arguments are copied in.
void CodeGenerator::generateAsyncFunction(FunctionDef* func, FunctionDef* previous_function) {
    useRuntime();
    std::string ret;
    {
        std::ostringstream saved;
        saved.swap(output);
        generateType(func->return_type.get());
        ret = output.str();
        output.swap(saved);
    }
    generateTemplateHeader(func->type_params);
    output << getIndent();
    if (func->is_static) output << "static ";
    output << "pycpp::Task<" << ret << "> " << func->name << "(";
    generateParameters(func, current_class != nullptr || !func->type_params.empty());
    output << ") {\n";
    indent();
    output << getIndent() << "return pycpp::spawn_task<" << ret << ">([=" << (current_class && !func->is_static ? ", this" : "")
           << "]() mutable -> " << ret << " {\n";
    indent();
    for (auto& stmt : func->body) generateStatement(stmt.get());
    dedent();
    output << getIndent() << "});\n";
    dedent();
    output << getIndent() << "}\n";
    popScope();
    current_function = previous_function;
}

// C++ attributes for @nodiscard, @deprecated and @noreturn   (fix.py5:attributes)
static std::string cppAttributes(const FunctionDef* func) {
    std::string out;
    for (const auto& d : func->decorators) {
        if (d == "nodiscard") out += "[[nodiscard]] ";
        else if (d == "deprecated") out += "[[deprecated]] ";
        else if (d == "noreturn") out += "[[noreturn]] ";
    }
    return out;
}

// Declaration only: "int add(int a, int b);"
void CodeGenerator::generatePrototype(FunctionDef* func) {
    if (func->is_async) {
        useRuntime();
        output << getIndent() << "pycpp::Task<";
        generateType(func->return_type.get());
        output << "> " << func->name << "(";
        generateParameters(func, true);
        output << ");\n";
        return;
    }
    output << getIndent() << cppAttributes(func);   // fix.py5:prototype-attributes
    generateType(func->return_type.get());
    output << " " << func->name << "(";
    generateParameters(func, true);
    output << ");\n";
}

// Collect the leading statements of a constructor that can become entries of the
// member initializer list: "self.x: T = expr" or "self.x = expr", where expr does not
// depend on 'self'. Only a leading run of such statements is taken, so statement
// order (and therefore any side effects) is unchanged.
void CodeGenerator::collectConstructorInitializers(FunctionDef* ctor, size_t start,
    std::vector<std::pair<std::string, std::string>>& inits, size_t& consumed_count) {
    std::set<std::string> seen;
    consumed_count = 0;

    for (size_t index = start; index < ctor->body.size(); ++index) {
        auto& stmt = ctor->body[index];
        std::string member;
        Expr* value = nullptr;

        if (auto var_decl = dynamic_cast<VarDecl*>(stmt.get())) {
            if (var_decl->var_name.find("self.") != 0 || !var_decl->value) break;
            member = var_decl->var_name.substr(5);
            value = var_decl->value.get();
        }
        else if (auto expr_stmt = dynamic_cast<ExprStmt*>(stmt.get())) {
            auto bin_op = dynamic_cast<BinaryOp*>(expr_stmt->expr.get());
            if (!bin_op || bin_op->op != "=") break;
            auto member_access = dynamic_cast<MemberAccess*>(bin_op->left.get());
            if (!member_access) break;
            auto self_ident = dynamic_cast<Identifier*>(member_access->object.get());
            if (!self_ident || self_ident->name != "self") break;
            member = member_access->member;
            value = bin_op->right.get();
        }
        else {
            break;
        }

        // inherited members can't go in this class's initializer list
        if (current_class && pycpp::isInheritedMember(current_class->name, member)) break;
        if (usesSelf(value) || seen.count(member)) break;
        seen.insert(member);

        // A by-value parameter of a heavy type (string, list, dict) is moved into the
        // member instead of being copied, when this is its only use: a later read of the
        // parameter (print("open", name) after self.name = name) must still see the value.
        std::string init_expr;
        bool moved = false;
        if (auto ident = dynamic_cast<Identifier*>(value)) {
            for (const auto& param : ctor->parameters) {
                if (param.name != ident->name || !param.type) continue;
                Type* t = param.type.get();
                bool by_value = !t->is_reference && !dynamic_cast<PointerType*>(t);
                bool heavy = dynamic_cast<ListType*>(t) || dynamic_cast<DictType*>(t);
                if (auto basic = dynamic_cast<BasicType*>(t)) {
                    heavy = (basic->name == "std::string" || basic->name == "str");
                }
                if (by_value && heavy && !t->is_const && pycpp::countNameUses(ctor->body, ident->name) == 1) moved = true;
                break;
            }
        }
        if (moved) {
            init_expr = "std::move(" + exprToString(value) + ")";
            needs_utility = true;
        }
        else {
            init_expr = exprToString(value);
        }

        inits.emplace_back(member, init_expr);
        consumed_count++;
    }
}

// Declared in a function, block or lambda (not at module level)
bool CodeGenerator::isLocalName(const std::string& name) {
    for (size_t i = scopes.size(); i-- > 1;)
        if (scopes[i].count(name)) return true;
    return false;
}

// A parameter of the lambda being generated (its type is not known here)
bool CodeGenerator::isLambdaParam(Identifier* id) {
    return id && lambda_params.count(id->name) && !lookupVar(id->name);
}

// `def main():` (no return type, or -> None) at module level: emitted as int main()
bool CodeGenerator::isVoidProgramMain(FunctionDef* func) const {
    if (!func || func->name != "main" || current_class || !func->type_params.empty()) return false;
    auto basic = dynamic_cast<BasicType*>(func->return_type.get());
    if (func->return_type && !basic) return false;
    return !basic || basic->name == "void" || basic->name == "None" || basic->name == "NoneType";
}

void CodeGenerator::generateFunction(FunctionDef* func) {
    FunctionDef* previous_function = current_function;
    current_function = func;

    last_statement_line = func->line;
    const bool is_constructor = (func->name == "__init__" && current_class);
    const bool is_generic = !func->type_params.empty();
    // Methods live in the class body and templates in the header, so both keep their
    // default arguments; a free function's definition does not repeat them.
    const bool include_defaults = current_class != nullptr || is_generic;

    pushScope();
    for (const auto& param : func->parameters) {
        if (param.name == "self" && current_class) continue;
        declareVar(param.name, param.type.get());
    }

    if (func->is_async && !is_constructor) {
        generateAsyncFunction(func, previous_function);
        return;
    }

    if (func->is_abstract && current_class) {   // fix.py5:abstract: @abstractmethod is pure virtual, the body is ignored
        output << getIndent() << "virtual ";
        generateType(func->return_type.get());
        output << " " << func->name << "(";
        generateParameters(func, true);
        output << ") = 0;\n";
        popScope();
        current_function = previous_function;
        return;
    }
    generateTemplateHeader(func->type_params);
    output << getIndent() << (is_constructor ? std::string() : cppAttributes(func));
    if (func->is_static) output << "static ";
    else if (current_class && class_is_polymorphic && !is_constructor && !is_generic) output << "virtual ";

    if (is_constructor) {
        output << current_class->name; // constructors take the class name
    }
    else if (isVoidProgramMain(func)) {
        output << "int main";   // def main(): the program's entry point still returns an exit status to C++
    }
    else {
        generateType(func->return_type.get());
        output << " " << func->name;
    }

    output << "(";
    generateParameters(func, include_defaults);
    output << ")";

    std::vector<std::pair<std::string, std::string>> inits;
    size_t consumed = 0;
    size_t super_statements = 0;   // 1 when the body starts with super().__init__(...)
    if (is_constructor) {
        // super().__init__(args) -> Base(args) at the start of the initializer list
        std::string base_init;
        if (!func->body.empty() && current_class && !current_class->base_class.empty()) {
            if (auto es = dynamic_cast<ExprStmt*>(func->body[0].get())) {
                auto call = dynamic_cast<CallExpr*>(es->expr.get());
                auto m = call ? dynamic_cast<MemberAccess*>(call->callee.get()) : nullptr;
                if (m && m->member == "__init__" && isSuperCall(m->object.get())) {
                    base_init = "(";
                    for (size_t i = 0; i < call->arguments.size(); ++i)
                        base_init += (i ? ", " : "") + exprToString(call->arguments[i].get());
                    base_init += ")";
                    super_statements = 1;
                }
            }
        }
        collectConstructorInitializers(func, super_statements, inits, consumed);
        if (super_statements) {
            inits.insert(inits.begin(), { current_class->base_class, base_init.substr(1, base_init.size() - 2) });
        }
        else if (current_class && isBuiltinExceptionName(current_class->base_class)) {
            for (const auto& p : func->parameters) {
                if (p.name == "self" || !p.type) continue;
                auto basic = dynamic_cast<BasicType*>(p.type.get());
                if (basic && (basic->name == "std::string" || basic->name == "str"))
                    inits.insert(inits.begin(), { current_class->base_class, p.name });
                break;   // only the first real parameter can be the message
            }
        }
        if (!inits.empty()) {
            output << "\n" << getIndent() << "    : ";
            for (size_t i = 0; i < inits.size(); ++i) {
                if (i > 0) output << ", ";
                output << inits[i].first << "(" << inits[i].second << ")";
            }
        }
    }

    const size_t first_body_stmt = super_statements + consumed;
    if (is_constructor && first_body_stmt >= func->body.size()) {
        output << " {}\n"; // everything went into the initializer list
        popScope();
        current_function = previous_function;
        return;
    }

    output << " {\n";
    indent();

    if (func->is_generator) {   // everything yielded is collected here
        output << getIndent();
        generateType(func->return_type.get());
        output << " pycpp_gen_result;\n";
    }
    for (size_t i = first_body_stmt; i < func->body.size(); ++i) {
        generateStatement(func->body[i].get());
    }

    if (func->is_generator) output << getIndent() << "return pycpp_gen_result;\n";

    // Add implicit return for main function if missing
    if ((func->name == "main" && func->return_type && func->return_type->name == "int") || isVoidProgramMain(func)) {
        bool has_return = false;
        for (auto& stmt : func->body) {
            if (dynamic_cast<ReturnStmt*>(stmt.get())) {
                has_return = true;
                break;
            }
        }
        if (!has_return) {
            output << getIndent() << "return 0;\n";
        }
    }

    // MSVC C4716 fallback for functions with no return.
    // Keep W0003 as a warning, but ensure the generated C++ compiles.
    if (func->name != "main" && !is_constructor && func->return_type) {
        const auto* basic_return = dynamic_cast<BasicType*>(func->return_type.get());
        const bool returns_void = basic_return &&
            (basic_return->name == "void" || basic_return->name == "None" ||
             basic_return->name == "auto");
        bool has_return = false;
        for (const auto& stmt : func->body) {
            if (dynamic_cast<ReturnStmt*>(stmt.get())) {
                has_return = true;
                break;
            }
        }
        if (!returns_void && !has_return) {   // fix.py4:fallthrough-return
            // `return {};` needs a default-constructible type. For anything else (a class whose
            // __init__ takes arguments) the unreachable end of the function aborts instead.
            static const std::set<std::string> defaultable_names = {
                "int", "float", "double", "bool", "char", "std::string", "str", "int8_t", "int16_t", "int32_t",
                "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "box", "shared", "weak" };
            Type* rt = func->return_type.get();
            bool defaultable = false;
            if (dynamic_cast<ListType*>(rt) || dynamic_cast<DictType*>(rt) || dynamic_cast<PointerType*>(rt))
                defaultable = true;
            else if (auto bt = dynamic_cast<BasicType*>(rt))
                defaultable = defaultable_names.count(bt->name) > 0 || pycpp::isEnum(bt->name);
            if (defaultable && !rt->is_reference) {
                output << getIndent() << "return {};\n";
            }
            else {
                require("exit");   // <cstdlib>
                output << getIndent() << "std::abort();\n";
            }
        }
    }

    dedent();
    output << getIndent() << "}\n";

    popScope();
    current_function = previous_function;
}

void CodeGenerator::extractMemberVariablesFromConstructor(FunctionDef* constructor, ClassDef* cls) {
    if (!constructor || !cls) return;

    // Track which member variables we've already processed from explicit attributes
    std::unordered_set<std::string> existing_members;
    for (auto& attr : cls->attributes) {
        std::string member_name = attr->var_name;
        if (member_name.find("self.") == 0) {
            member_name = member_name.substr(5);
        }
        existing_members.insert(member_name);
    }

    // Look for member variables in constructor body
    for (auto& stmt : constructor->body) {
        // Handle variable declarations like: self.name: str = name
        if (auto var_decl = dynamic_cast<VarDecl*>(stmt.get())) {
            if (var_decl->var_name.find("self.") == 0) {
                std::string member_name = var_decl->var_name.substr(5);

                if (existing_members.find(member_name) == existing_members.end()) {
                    // This is a new member variable declared in constructor
                    auto new_attr = std::make_unique<VarDecl>();
                    new_attr->var_name = var_decl->var_name;

                    // Copy the type (deep, so list[T], dict[K, V] and generics survive)
                    new_attr->type = cloneType(var_decl->type.get());
                    if (new_attr->type) {
                        new_attr->type->is_reference = false; // a member is never a reference
                    }

                    // Copy the value if present
                    if (var_decl->value) {
                        // For now, we'll just mark that there's a value without deep copying
                        // In a full implementation, you'd want to clone the expression tree
                        new_attr->value = nullptr; // Simplified
                    }

                    cls->attributes.push_back(std::move(new_attr));
                    existing_members.insert(member_name);
                    pycpp::debugLog() << "Extracted member variable from constructor: " << member_name << std::endl;
                }
            }
        }
        // Handle member assignments like: self.health = hp
        else if (auto expr_stmt = dynamic_cast<ExprStmt*>(stmt.get())) {
            if (auto bin_op = dynamic_cast<BinaryOp*>(expr_stmt->expr.get())) {
                if (bin_op->op == "=") {
                    if (auto member_access = dynamic_cast<MemberAccess*>(bin_op->left.get())) {
                        if (auto self_ident = dynamic_cast<Identifier*>(member_access->object.get())) {
                            if (self_ident->name == "self") {
                                std::string member_name = member_access->member;

                                if (existing_members.find(member_name) == existing_members.end()) {
                                    // This is a new member assignment, create a member variable
                                    auto new_attr = std::make_unique<VarDecl>();
                                    new_attr->var_name = "self." + member_name;

                                    // Try to infer type from the assignment
                                    if (auto right_ident = dynamic_cast<Identifier*>(bin_op->right.get())) {
                                        // Look for the parameter type
                                        for (const auto& param : constructor->parameters) {
                                            if (param.name == right_ident->name && param.type) {
                                                new_attr->type = cloneType(param.type.get());
                                                if (new_attr->type) {
                                                    // 'const &str' parameter -> plain std::string member
                                                    new_attr->type->is_reference = false;
                                                    new_attr->type->is_const = false;
                                                }
                                                break;
                                            }
                                        }
                                    }
                                    else if (dynamic_cast<IntLiteral*>(bin_op->right.get())) {
                                        auto int_type = std::make_unique<BasicType>();
                                        int_type->name = "int";
                                        new_attr->type = std::move(int_type);
                                    }
                                    else if (dynamic_cast<StringLiteral*>(bin_op->right.get())) {
                                        auto str_type = std::make_unique<BasicType>();
                                        str_type->name = "std::string";
                                        new_attr->type = std::move(str_type);
                                    }
                                    else if (dynamic_cast<FloatLiteral*>(bin_op->right.get())) {
                                        auto float_type = std::make_unique<BasicType>();
                                        float_type->name = "float";
                                        new_attr->type = std::move(float_type);
                                    }
                                    else if (dynamic_cast<BoolLiteral*>(bin_op->right.get())) {
                                        auto bool_type = std::make_unique<BasicType>();
                                        bool_type->name = "bool";
                                        new_attr->type = std::move(bool_type);
                                    }

                                    // otherwise the type the analyzer inferred: self.v = Vec(1, 2), self.b = move(b)
                                    if (!new_attr->type && bin_op->member_type)
                                        new_attr->type = cloneType(bin_op->member_type.get());

                                    // If we couldn't determine the type, use auto
                                    if (!new_attr->type) {
                                        auto auto_type = std::make_unique<BasicType>();
                                        auto_type->name = "auto";
                                        new_attr->type = std::move(auto_type);
                                    }

                                    cls->attributes.push_back(std::move(new_attr));
                                    existing_members.insert(member_name);
                                    pycpp::debugLog() << "Inferred member variable from assignment: " << member_name << std::endl;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

void CodeGenerator::generateClass(ClassDef* cls) {
    ClassDef* previous_class = current_class;
    current_class = cls;

    generateTemplateHeader(cls->type_params);
    const bool saved_poly = class_is_polymorphic;
    class_is_polymorphic = !cls->base_class.empty() || pycpp::hasSubclasses(cls->name);
    if (isBuiltinExceptionName(cls->base_class)) useRuntime();
    output << getIndent() << "class " << cls->name;

    if (!cls->base_class.empty()) {
        output << " : public " << cls->base_class;
    }

    output << " {\n";
    output << getIndent() << "public:\n";
    indent();

    // Extract member variables from constructors first
    for (auto& method : cls->methods) {
        if (method->name == "__init__") {
            extractMemberVariablesFromConstructor(method.get(), cls);
        }
    }

    // Generate member variable declarations from ALL attributes
    pycpp::debugLog() << "Generating class " << cls->name << " with " << cls->attributes.size() << " attributes" << std::endl;

    for (auto& attr : cls->attributes) {
        // Extract member name from "self.member_name" pattern
        std::string member_name = attr->var_name;
        if (member_name.find("self.") == 0) {
            member_name = member_name.substr(5); // Remove "self." prefix
        }

        // already declared by a base class: redeclaring would shadow it
        if (pycpp::isInheritedMember(cls->name, member_name)) continue;

        output << getIndent();
        generateType(attr->type.get());
        output << " " << member_name;

        // Only a default given in the class body itself is emitted; values assigned in
        // __init__ go through the constructor's initializer list.
        if (attr->value) {
            output << " = ";
            generateExpression(attr->value.get());
        }
        output << ";\n";
    }

    // __del__: RAII. The destructor runs it when the object goes away (end of scope, reassignment,
    // mem.free, the owning box being emptied). Such an object is cleaned up exactly once, so it is
    // move-only: moving it hands the duty (the alive flag) to the new object.
    bool has_del = false;
    for (auto& method : cls->methods) if (method->name == "__del__") has_del = true;
    if (has_del) {
        useRuntime();
        const bool owns_flag = !ancestorHasDel(cls->name);
        const std::string n = cls->name;
        const std::string run = "if (pycpp_alive_.take()) pycpp::run_del(\"" + pycpp::unmangleKeyword(n) + "\", [this] { this->__del__(); });";
        if (owns_flag) output << getIndent() << "pycpp::alive_flag pycpp_alive_;   // __del__ still owed\n";
        output << getIndent() << (pycpp::hasSubclasses(n) && cls->base_class.empty() ? "virtual " : "")
               << "~" << n << "() { " << run << " }\n";
        bool has_init = false;
        for (auto& method : cls->methods) if (method->name == "__init__") has_init = true;
        if (!has_init) output << getIndent() << n << "() = default;\n";
        output << getIndent() << n << "(" << n << "&&) = default;\n";
        output << getIndent() << n << "& operator=(" << n << "&& pycpp_other) noexcept {\n";
        indent();
        output << getIndent() << "if (this == &pycpp_other) return *this;\n";
        output << getIndent() << run << "   // the old value is gone\n";
        if (!cls->base_class.empty())
            output << getIndent() << cls->base_class << "::operator=(std::move(pycpp_other));\n";
        for (auto& attr : cls->attributes) {
            std::string member_name = attr->var_name;
            if (member_name.find("self.") == 0) member_name = member_name.substr(5);
            if (pycpp::isInheritedMember(n, member_name)) continue;
            output << getIndent() << member_name << " = std::move(pycpp_other." << member_name << ");\n";
        }
        if (owns_flag) output << getIndent() << "pycpp_alive_ = std::move(pycpp_other.pycpp_alive_);\n";
        output << getIndent() << "return *this;\n";
        dedent();
        output << getIndent() << "}\n";
    }
    else if (pycpp::hasSubclasses(cls->name)) {
        // A declared destructor would suppress the implicit move operations (objects would be
        // copied instead of moved, and a class holding a box could not be moved at all)
        const std::string n = cls->name;
        output << getIndent() << "virtual ~" << n << "() = default;\n";
        bool has_init = false;
        for (auto& method : cls->methods) if (method->name == "__init__") has_init = true;
        if (!has_init) output << getIndent() << n << "() = default;\n";
        output << getIndent() << n << "(const " << n << "&) = default;\n";
        output << getIndent() << n << "(" << n << "&&) = default;\n";
        output << getIndent() << n << "& operator=(const " << n << "&) = default;\n";
        output << getIndent() << n << "& operator=(" << n << "&&) = default;\n";
    }

    // Generate methods, separated by blank lines
    bool first_method = true;
    for (auto& method : cls->methods) {
        if (first_method) {
            if (!cls->attributes.empty()) output << "\n";
            first_method = false;
        }
        else {
            output << "\n";
        }
        generateFunction(method.get());
    }

    generateOperatorMethods(cls->name, cls->methods);

    // __str__ makes print(obj), str(obj) and f"{obj}" work
    if (cls->type_params.empty()) {
        for (auto& method : cls->methods) {
            if (method->name != "__str__") continue;
            if (method->line > 0 && pycpp::lineDirectives() && !pycpp::source().name.empty())   // debugger: def __str__
                output << "\n#line " << method->line << " \"" << cppEscape(pycpp::source().name) << "\"";
            output << "\n" << getIndent() << "friend std::ostream& operator<<(std::ostream& os, const " << cls->name
                   << "& self) { return os << const_cast<" << cls->name << "&>(self).__str__(); }\n";
            break;
        }
    }

    dedent();
    output << getIndent() << "};\n";

    class_is_polymorphic = saved_poly;
    current_class = previous_class;
}

bool CodeGenerator::hasConstructorWithInitializers(ClassDef* cls) {
    for (auto& method : cls->methods) {
        if (method->name == "__init__") {
            return true;
        }
    }
    return false;
}

void CodeGenerator::generateVarDecl(VarDecl* var) {
    output << getIndent();

    // Check if it's a member variable (starts with "self.") 
    if (var->var_name.find("self.") == 0) {
        std::string member_name = var->var_name.substr(5);

        if (current_class && !current_function) {
            // In class context (not in method): generate as member variable declaration
            generateType(var->type.get());
            output << " " << member_name;

            if (var->value) {
                output << " = ";
                generateExpression(var->value.get());
            }
            output << ";\n";
        }
        else {
            // In method context: generate as member assignment
            output << "this->" << member_name;

            if (var->value) {
                output << " = ";
                generateExpression(var->value.get());
            }
            output << ";\n";
        }
    }
    else {
        // Regular variable declaration
        generateType(var->type.get());
        output << " " << var->var_name;

        if (var->value) {
            output << " = ";

            // `x: int = input(...)`: convert the entered text to the declared type
            if (auto call_expr = dynamic_cast<CallExpr*>(var->value.get())) {
                if (auto ident = dynamic_cast<Identifier*>(call_expr->callee.get())) {
                    if (ident->name == "input" && var->type) {
                        if (auto basic = dynamic_cast<BasicType*>(var->type.get())) {
                            static const std::set<std::string> ints = { "int", "int8_t", "int16_t", "int32_t", "int64_t" };
                            std::string conv;
                            if (ints.count(basic->name)) conv = "pycpp::to_int<" + basic->name + ">";
                            else if (basic->name == "float") conv = "pycpp::to_float";
                            else if (basic->name == "double") conv = "pycpp::to_double";
                            else if (basic->name == "bool") conv = "pycpp::parse_bool";
                            if (!conv.empty()) {
                                useRuntime();
                                output << conv << "(";
                                generateExpression(var->value.get());   // input() runs exactly once
                                output << ");\n";
                                return;
                            }
                        }
                    }
                }
            }

            if (auto basic = dynamic_cast<BasicType*>(var->type.get()); basic && basic->name == "char") {
                useRuntime();
                output << "pycpp::to_char(";
                generateExpression(var->value.get());
                output << ");\n";
                return;
            }

            // Default case - no special conversion needed
            generateExpression(var->value.get());
        }
        output << ";\n";
    }
}

void CodeGenerator::generateType(Type* type) {
    if (type && type->is_const) {
        output << "const ";
    }

    if (auto basic_type = dynamic_cast<BasicType*>(type)) {
        // Map PyCPP types to C++ types
        if (basic_type->name == "str" || basic_type->name == "std::string") {
            require("string");
            output << "std::string";
        }
        else if (basic_type->name == "None" || basic_type->name == "NoneType") {
            output << "void";
        }
        else if ((basic_type->name == "box" || basic_type->name == "shared" || basic_type->name == "weak") &&
                 basic_type->type_args.size() == 1) {
            // box[T] / shared[T] / weak[T]: the smart pointers (unique, reference-counted, non-owning)
            require("memory");
            output << (basic_type->name == "box" ? "std::unique_ptr<" : basic_type->name == "shared" ? "std::shared_ptr<"
                                                                                                     : "std::weak_ptr<");
            generateType(basic_type->type_args[0].get());
            output << ">";
            return;
        }
        else {
            output << cppTypeText(basic_type->name);
        }

        // Generic arguments: Container[int] -> Container<int>
        if (!basic_type->type_args.empty()) {
            output << "<";
            for (size_t i = 0; i < basic_type->type_args.size(); ++i) {
                if (i > 0) output << ", ";
                generateType(basic_type->type_args[i].get());
            }
            output << ">";
        }
    }
    else if (auto pointer_type = dynamic_cast<PointerType*>(type)) {
        generateType(pointer_type->base_type.get());
        output << "*";
    }
    else if (auto list_type = dynamic_cast<ListType*>(type)) {
        require("vector");
        output << "std::vector<";
        generateType(list_type->element_type.get());
        output << ">";
    }
    else if (auto dict_type = dynamic_cast<DictType*>(type)) {
        useRuntime();   // pycpp::dict: insertion-ordered hash map (Python's dict)
        output << "pycpp::dict<";
        generateType(dict_type->key_type.get());
        output << ", ";
        generateType(dict_type->value_type.get());
        output << ">";
    }
    else {
        output << "auto";
    }

    if (type && type->is_reference) {
        output << "&";
    }
}

void CodeGenerator::generateExpression(Expr* expr) {
    if (!expr) {
        output << "/* null expression */";
        return;
    }
    if (expr->truthy) {
        useRuntime();
        expr->truthy = false;
        output << "pycpp::to_bool(";
        generateExpression(expr);
        output << ")";
        expr->truthy = true;
        return;
    }
    if (auto comp = dynamic_cast<Comprehension*>(expr)) { generateComprehension(comp); return; }
    if (auto fs = dynamic_cast<FString*>(expr)) { generateFString(fs); return; }
    if (auto lambda = dynamic_cast<Lambda*>(expr)) { generateLambda(lambda); return; }
    if (auto tuple = dynamic_cast<TupleLiteral*>(expr)) {
        output << "std::make_tuple(";
        for (size_t i = 0; i < tuple->elements.size(); ++i) {
            if (i > 0) output << ", ";
            output << listLiteralPrefix(tuple->elements[i].get());   // a braced list needs a real type
            generateExpression(tuple->elements[i].get());
        }
        output << ")";
        return;
    }

    // Handle CallExpr first - using the COMPREHENSIVE approach
    if (auto call_expr = dynamic_cast<CallExpr*>(expr)) {
        // a[i] is indexing, not a call
        if (call_expr->is_subscript && call_expr->arguments.size() == 1) {
            if (auto slice = dynamic_cast<SliceExpr*>(call_expr->arguments[0].get())) {   // xs[1:3], s[::-1]
                subscript_write = false;
                useRuntime();
                output << "pycpp::slice(";
                generateObjectOperand(call_expr->callee.get());
                output << ", ";
                generateSliceBounds(slice);
                output << ")";
                return;
            }
            // [fix2] bounds-checked, Python-style indexing: a[-1] works, a[99] raises IndexError
            useRuntime();
            const bool for_write = subscript_write;   // only the outermost subscript of `x[i] = v`
            const bool for_update = subscript_update; // ... or of `x[i] += v`
            subscript_write = false;
            subscript_update = false;
            if (call_expr->str_item) {
                output << "pycpp::str_at(";
                generateExpression(call_expr->callee.get());
                output << ", ";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
                return;
            }
            // t[0] on a tuple -> std::get<0>(t)
            if (auto tuple_index = dynamic_cast<IntLiteral*>(call_expr->arguments[0].get())) {
                const TypeInfo callee_info = exprTypeInfo(call_expr->callee.get());
                if (callee_info.known && callee_info.ptr == 0 && callee_info.cls == "std::tuple") {
                    output << "std::get<" << tuple_index->value << ">(";
                    generateObjectOperand(call_expr->callee.get());
                    output << ")";
                    return;
                }
            }
            output << (for_write ? "pycpp::at_w(" : for_update ? "pycpp::at_rw(" : "pycpp::at(");
            generateObjectOperand(call_expr->callee.get());
            output << ", ";
            generateExpression(call_expr->arguments[0].get());
            output << ")";
            return;
        }
        if (call_expr->is_subscript) {
            generateObjectOperand(call_expr->callee.get());   // [fix.py]
            output << "[";
            for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                if (i > 0) output << ", ";
                generateExpression(call_expr->arguments[i].get());
            }
            output << "]";
            return;
        }

        // mem.alloc[T](args) -> new T(args), mem.free(p) -> delete p
        if (auto mem_member = dynamic_cast<MemberAccess*>(call_expr->callee.get())) {
            auto mem_ident = dynamic_cast<Identifier*>(mem_member->object.get());
            if (mem_ident && mem_ident->name == "mem" && !lookupVar("mem")) {
                if (mem_member->member == "alloc" && !call_expr->type_args.empty()) {
                    output << "new ";
                    generateType(call_expr->type_args[0].get());
                    output << "(";
                    for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                        if (i > 0) output << ", ";
                        generateExpression(call_expr->arguments[i].get());
                    }
                    output << ")";
                    return;
                }
                if (mem_member->member == "free" && call_expr->arguments.size() == 1) {
                    output << "delete ";
                    generateExpression(call_expr->arguments[0].get());
                    return;
                }
            }
        }

        // box[T](args) -> std::make_unique<T>(args), shared[T](args) -> std::make_shared<T>(args),
        // weak[T](s) -> std::weak_ptr<T>(s), move(x) -> std::move(x)
        if (auto own = dynamic_cast<Identifier*>(call_expr->callee.get());
            own && !lookupVar(own->name) && !shadowed_builtins.count(own->name) &&
            (((own->name == "box" || own->name == "shared" || own->name == "weak") && call_expr->type_args.size() == 1) ||
             (own->name == "move" && call_expr->type_args.empty() && call_expr->arguments.size() == 1))) {
            if (own->name == "move") {
                require("utility");
                output << "std::move(";
            }
            else {
                require("memory");
                output << (own->name == "box" ? "std::make_unique<" : own->name == "shared" ? "std::make_shared<"
                                                                                             : "std::weak_ptr<");
                generateType(call_expr->type_args[0].get());
                output << ">(";
            }
            for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                if (i > 0) output << ", ";
                generateExpression(call_expr->arguments[i].get());
            }
            output << ")";
            return;
        }
        // pycpp::borrow(b) / pycpp::deref(b): inserted by the analyzer where a box is lent
        if (auto helper = dynamic_cast<Identifier*>(call_expr->callee.get()); helper && helper->name.rfind("pycpp::", 0) == 0) {
            useRuntime();
            output << helper->name << "(";
            for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                if (i > 0) output << ", ";
                generateExpression(call_expr->arguments[i].get());
            }
            output << ")";
            return;
        }

        // Name[T](args): explicit generic arguments -> Name<T>(args)
        if (!call_expr->type_args.empty()) {
            generateExpression(call_expr->callee.get());
            output << "<";
            for (size_t i = 0; i < call_expr->type_args.size(); ++i) {
                if (i > 0) output << ", ";
                generateType(call_expr->type_args[i].get());
            }
            output << ">(";
            for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                if (i > 0) output << ", ";
                generateExpression(call_expr->arguments[i].get());
            }
            output << ")";
            return;
        }

        // Direction(5): the member with that value (ValueError if there is none)
        if (auto en = dynamic_cast<Identifier*>(call_expr->callee.get());
            en && pycpp::isEnum(en->name) && !lookupVar(en->name) && call_expr->arguments.size() == 1) {
            output << "pycpp_enum_from_value(" << en->name << "{}, static_cast<long long>(";
            generateExpression(call_expr->arguments[0].get());
            output << "))";
            return;
        }

        // A user function named like a built-in (def log(...), from util import filter) shadows
        // it, as in Python: call the user's function. It is qualified with the module namespace
        // so C library functions of the same name (::log, ::round) cannot win overload resolution.
        if (auto user_ident = dynamic_cast<Identifier*>(call_expr->callee.get())) {
            const bool local_callable = lookupVar(user_ident->name) && pycpp::isBuiltinFunctionName(user_ident->name);
            if (local_callable || shadowed_builtins.count(user_ident->name)) {
                if (!local_callable && !module_namespace.empty()) output << module_namespace << "::";
                output << user_ident->name << "(";
                for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                    if (i > 0) output << ", ";
                    generateExpression(call_expr->arguments[i].get());
                }
                output << ")";
                return;
            }
        }

        // module.function(args): module functions are plain functions in C++
        if (auto module_member = dynamic_cast<MemberAccess*>(call_expr->callee.get())) {
            if (isModuleExpr(module_member->object.get())) {
                const std::string module_ns = moduleNamespaceOf(module_member->object.get());
                if (!module_ns.empty()) output << module_ns << "::";
                output << module_member->member << "(";
                for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                    if (i > 0) output << ", ";
                    generateExpression(call_expr->arguments[i].get());
                }
                output << ")";
                return;
            }
        }

        std::string function_name;

        // Extract function name whether it's direct call or member access
        if (auto ident = dynamic_cast<Identifier*>(call_expr->callee.get())) {
            function_name = ident->name;

            // Check if this might be a class constructor
            pycpp::debugLog() << "Generating call expression, might be constructor: " << function_name << std::endl;
        }
        else if (auto member_access = dynamic_cast<MemberAccess*>(call_expr->callee.get())) {
            if (auto obj_ident = dynamic_cast<Identifier*>(member_access->object.get())) {
                function_name = obj_ident->name + "." + member_access->member;
            }
            else {
                // Handle nested member access if needed
                function_name = "member_access"; // fallback
            }
        }

        // Handle built-in functions - COMPREHENSIVE with type conversions
        if (function_name == "pycpp_yield") {   // yield v -> pycpp_gen_result.push_back(v)
            output << "pycpp_gen_result.push_back(";
            if (!call_expr->arguments.empty()) {
                output << listLiteralPrefix(call_expr->arguments[0].get());
                generateExpression(call_expr->arguments[0].get());
            }
            output << ")";
            return;
        }
        if (function_name == "assert") {
            require("assert"); // -> <cassert>
            if (call_expr->arguments.empty()) { output << "assert(true)"; return; }
            // Double parentheses keep commas inside templates from splitting the macro
            output << "assert((";
            generateExpression(call_expr->arguments[0].get());
            output << ")";
            if (call_expr->arguments.size() > 1) {
                output << " && ";
                generateExpression(call_expr->arguments[1].get());
            }
            output << ")";
            return;
        }
        else         if (function_name == "print" && (keywordValue(call_expr, "sep") || keywordValue(call_expr, "end") || keywordValue(call_expr, "flush"))) {   /* fix.py2:print */
            require("iostream");
            useRuntime();
            Expr* sep = keywordValue(call_expr, "sep");
            Expr* end = keywordValue(call_expr, "end");
            Expr* flush = keywordValue(call_expr, "flush");
            output << "std::cout";
            bool first = true;
            for (auto& arg : call_expr->arguments) {
                if (isKeywordArg(arg.get())) continue;
                if (!first) {
                    output << " << pycpp::to_str(";
                    if (sep) generateExpression(sep); else output << "std::string(\" \")";
                    output << ")";
                }
                first = false;
                output << " << pycpp::to_str(" << listLiteralPrefix(arg.get());
                generateExpression(arg.get());
                output << ")";
            }
            output << " << pycpp::to_str(";
            if (end) generateExpression(end); else output << "std::string(\"\\n\")";
            output << ")";
            auto flush_false = dynamic_cast<BoolLiteral*>(flush);
            if (flush && !(flush_false && !flush_false->value)) output << " << std::flush";
            return;
        }
        else if (function_name == "print") {
            require("iostream");
            output << "std::cout";
            for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                if (i > 0) output << " << ' '";
                useRuntime();
                output << " << pycpp::to_str(" << listLiteralPrefix(call_expr->arguments[i].get());
                generateExpression(call_expr->arguments[i].get());
                output << ")";
            }
            output << " << '\\n'";
            return;
        }
        else if (function_name == "input") {
            require("iostream");
            require("string");
            if (call_expr->arguments.size() > 0) {
                // Print prompt first, then get input
                output << lambdaCapture() << "() { ";
                output << "std::cout << ";
                generateExpression(call_expr->arguments[0].get());
                output << " << std::flush; ";
                output << "std::string input; ";
                output << "std::getline(std::cin, input); ";
                output << "return input; }()";
            }
            else {
                output << lambdaCapture() << "() { std::string input; std::getline(std::cin, input); return input; }()";
            }
            return;
        }
        else if (function_name == "len") {
            if (auto text = call_expr->arguments.empty() ? nullptr
                                                         : dynamic_cast<StringLiteral*>(call_expr->arguments[0].get())) {
                output << text->value.size();   // len("title"): a C++ string literal has no .size()
            }
            else if (call_expr->arguments.size() > 0) {
                // an int, as in Python: len(xs) - 1 must be -1 for an empty list, not a huge size_t.
                // A class or struct with __len__ is measured by it.
                useRuntime();
                output << "static_cast<int>(pycpp::py_len(";
                generateIterable(call_expr->arguments[0].get());
                output << "))";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "type" && call_expr->arguments.size() == 1) {   // [fix.py]
            useRuntime();
            output << "pycpp::type_of(" << listLiteralPrefix(call_expr->arguments[0].get());
            generateExpression(call_expr->arguments[0].get());
            output << ")";
            return;
        }
        else if ((function_name == "any" || function_name == "all") && call_expr->arguments.size() == 1) {
            useRuntime();
            output << "pycpp::" << function_name << "(" << listLiteralPrefix(call_expr->arguments[0].get());
            generateExpression(call_expr->arguments[0].get());
            output << ")";
            return;
        }
        else if (function_name == "repr" && call_expr->arguments.size() == 1) {
            useRuntime();
            output << "pycpp::to_repr(";
            generateExpression(call_expr->arguments[0].get());
            output << ")";
            return;
        }
        else if (function_name == "isinstance" && call_expr->arguments.size() == 2) {   /* fix.py2:isinstance-cg */
            useRuntime();
            Expr* subject = call_expr->arguments[0].get();
            std::vector<Expr*> kinds;
            if (auto kind_tuple = dynamic_cast<TupleLiteral*>(call_expr->arguments[1].get()))
                for (auto& e : kind_tuple->elements) kinds.push_back(e.get());
            else kinds.push_back(call_expr->arguments[1].get());
            static const std::set<std::string> builtin_kinds = { "int", "float", "str", "bool", "list", "dict", "set", "tuple" };
            output << "(";
            for (size_t i = 0; i < kinds.size(); ++i) {
                if (i > 0) output << " || ";
                auto kind_id = dynamic_cast<Identifier*>(kinds[i]);
                const std::string kind_name = kind_id ? kind_id->name : std::string("void");
                if (builtin_kinds.count(kind_name)) output << "pycpp::isinst_" << kind_name << "(";
                else output << "pycpp::is_instance<" << kind_name << ">(";
                output << listLiteralPrefix(subject);
                generateExpression(subject);
                output << ")";
            }
            output << ")";
            return;
        }
        else if (function_name == "int" || function_name == "float" ||
                 function_name == "str" || function_name == "bool") {
            if (call_expr->arguments.empty()) {
                if (function_name == "int") output << "0";
                else if (function_name == "float") output << "0.0f";
                else if (function_name == "str") { require("string"); output << "std::string()"; }
                else output << "false";
                return;
            }
            // int("42"), float("3.5"), str(x), bool(x): resolved by argument type in the runtime
            useRuntime();
            output << "pycpp::to_" << function_name << "(" << listLiteralPrefix(call_expr->arguments[0].get());
            generateExpression(call_expr->arguments[0].get());
            if (function_name == "int" && call_expr->arguments.size() >= 2) {   // int(text, base)
                output << ", ";
                generateExpression(call_expr->arguments[1].get());
            }
            output << ")";
            return;
        }
        else if ((function_name == "list" || function_name == "set") && call_expr->arguments.size() == 1) {
            output << lambdaCapture() << "() { auto&& pycpp_c = ";
            generateIterable(call_expr->arguments[0].get());   // a braced list needs a real type
            output << "; return std::" << (function_name == "list" ? "vector" : "set")
                   << "<std::decay_t<decltype(*pycpp_c.begin())>>(pycpp_c.begin(), pycpp_c.end()); }()";
            return;
        }
        else if ((function_name == "dict" || function_name == "list" || function_name == "set") &&
                 call_expr->arguments.empty()) {
            output << "{}";   // takes its type from the declaration it initialises
            return;
        }
        else if (function_name == "dict" && call_expr->arguments.size() == 1) {
            output << lambdaCapture() << "() { auto&& pycpp_c = ";
            generateExpression(call_expr->arguments[0].get());
            output << "; return std::decay_t<decltype(pycpp_c)>(pycpp_c); }()";
            return;
        }
        else if (function_name == "list") {
            if (call_expr->arguments.size() > 0) {
                output << "std::vector<decltype(";
                generateExpression(call_expr->arguments[0].get());
                output << ")>(";
                generateExpression(call_expr->arguments[0].get());
                output << ".begin(), ";
                generateExpression(call_expr->arguments[0].get());
                output << ".end())";
            }
            else {
                output << "std::vector<int>()";
            }
            return;
        }
        else if (function_name == "dict") {
            output << "pycpp::dict<auto, auto>()";
            return;
        }
        else if (function_name == "tuple") {
            if (call_expr->arguments.size() > 0) {
                output << "std::make_tuple(";
                for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                    generateExpression(call_expr->arguments[i].get());
                    if (i < call_expr->arguments.size() - 1) output << ", ";
                }
                output << ")";
            }
            else {
                output << "std::tuple<>()";
            }
            return;
        }
        else if (function_name == "set") {
            if (call_expr->arguments.size() > 0) {
                output << "std::set<decltype(*(";
                generateExpression(call_expr->arguments[0].get());
                output << ").begin())>(";
                generateExpression(call_expr->arguments[0].get());
                output << ".begin(), ";
                generateExpression(call_expr->arguments[0].get());
                output << ".end())";
            }
            else {
                output << "std::set<int>()";
            }
            return;
        }
        else if ((function_name == "min" || function_name == "max") && keywordValue(call_expr, "key")) {   /* fix.py2:minmax-key */
            require("algorithm");
            std::vector<Expr*> items;
            for (auto& arg : call_expr->arguments) if (!isKeywordArg(arg.get())) items.push_back(arg.get());
            if (items.empty()) { output << "0"; return; }
            Expr* key = keywordValue(call_expr, "key");
            // max(xs, key=...) is the element of xs itself (Python returns the object, not a copy);
            // a temporary container (max([a, b], key=...)) gives a value, as it does not outlive the call
            const bool of_existing = items.size() == 1 &&
                (dynamic_cast<Identifier*>(items[0]) || dynamic_cast<MemberAccess*>(items[0]));
            output << lambdaCapture() << "()" << (of_existing ? " -> decltype(auto)" : "") << " { ";
            if (items.size() == 1) {
                output << "auto&& pycpp_c = " << listLiteralPrefix(items[0]);
                generateExpression(items[0]);
                output << "; ";
            }
            else {
                output << "auto pycpp_c = std::vector<std::common_type_t<";
                for (size_t i = 0; i < items.size(); ++i) {
                    output << (i ? ", " : "") << "std::decay_t<decltype(";
                    generateExpression(items[i]);
                    output << ")>";
                }
                output << ">>{";
                for (size_t i = 0; i < items.size(); ++i) {
                    if (i > 0) output << ", ";
                    generateExpression(items[i]);
                }
                output << "}; ";
            }
            output << "auto pycpp_key = ";
            if (auto key_id = dynamic_cast<Identifier*>(key); key_id && key_id->name == "len")
                output << "[](const auto& x) { return static_cast<int>(x.size()); }";
            else generateExpression(key);
            useRuntime();   // pycpp::unconst
            useRuntime();
            output << "; pycpp::require_items(pycpp_c, \"" << function_name << "\"); return *std::" << function_name
                   << "_element(pycpp_c.begin(), pycpp_c.end(), [&](const auto& a, const auto& b) { "
                      "return pycpp_key(pycpp::unconst(a)) < pycpp_key(pycpp::unconst(b)); }); }()";
            return;
        }
        else if (function_name == "min" || function_name == "max") {
            useRuntime();
            if (call_expr->arguments.empty()) { output << "0"; return; }
            output << "pycpp::" << function_name << (call_expr->arguments.size() == 1 ? "_item(" : "_of(");
            for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                if (i > 0) output << ", ";
                if (call_expr->arguments.size() == 1) generateIterable(call_expr->arguments[i].get());
                else generateExpression(call_expr->arguments[i].get());
            }
            output << ")";
            return;
        }
        else if (function_name == "sum") {
            if (call_expr->arguments.empty()) { output << "0"; return; }
            useRuntime();
            output << "pycpp::sum_of(";
            generateIterable(call_expr->arguments[0].get());
            if (call_expr->arguments.size() > 1) {
                output << ", ";
                Expr* from = argOrKeyword(call_expr, 1, "start");
                generateExpression(from ? from : call_expr->arguments[1].get());
            }
            output << ")";
            return;
        }
        else if (function_name == "abs") {
            if (call_expr->arguments.size() > 0) {
                output << "std::abs(";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "exit" || function_name == "quit") {   // exit(code): end the program now
            require("exit");   // <cstdlib>
            output << "std::exit(";
            if (call_expr->arguments.empty()) output << "0";
            else generateExpression(call_expr->arguments[0].get());
            output << ")";
            return;
        }
        else if (function_name == "round") {
            // Python's round: ties to even, an int without ndigits (pycpp_runtime.h)
            if (call_expr->arguments.size() > 0) {
                useRuntime();
                output << "pycpp::py_round(";
                for (size_t i = 0; i < call_expr->arguments.size() && i < 2; ++i) {
                    if (i > 0) output << ", ";
                    generateExpression(call_expr->arguments[i].get());
                }
                output << ")";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "pow") {
            if (call_expr->arguments.size() < 2) { output << "1"; return; }
            useRuntime();
            const bool three = call_expr->arguments.size() == 3;
            const bool real = !three && isNegativeIntLiteral(call_expr->arguments[1].get());
            output << (three ? "pycpp::powmod(" : "pycpp::power(");
            if (real) output << "static_cast<double>(";
            generateExpression(call_expr->arguments[0].get());
            if (real) output << ")";
            for (size_t i = 1; i < call_expr->arguments.size(); ++i) {
                output << ", ";
                generateExpression(call_expr->arguments[i].get());
            }
            output << ")";
            return;
        }
        else if (function_name == "random" || function_name == "uniform" || function_name == "hash" ||
                 function_name == "reduce") {
            useRuntime();
            output << "pycpp::" << (function_name == "hash" ? "hash_of" : function_name == "reduce" ? "reduce"
                                    : function_name == "random" ? "random_unit" : "uniform") << "(";
            for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                if (i > 0) output << ", ";
                if (function_name == "reduce" && i == 1) generateIterable(call_expr->arguments[i].get());
                else generateExpression(call_expr->arguments[i].get());
            }
            output << ")";
            return;
        }
        else if (function_name == "sqrt") {
            if (call_expr->arguments.size() > 0) {
                output << "std::sqrt(";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "sin") {
            if (call_expr->arguments.size() > 0) {
                output << "std::sin(";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "cos") {
            if (call_expr->arguments.size() > 0) {
                output << "std::cos(";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
            }
            else {
                output << "1";
            }
            return;
        }
        else if (function_name == "tan") {
            if (call_expr->arguments.size() > 0) {
                output << "std::tan(";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "log") {
            if (call_expr->arguments.size() > 0) {
                output << "std::log(";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "log10") {
            if (call_expr->arguments.size() > 0) {
                output << "std::log10(";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "exp") {
            if (call_expr->arguments.size() > 0) {
                output << "std::exp(";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
            }
            else {
                output << "1";
            }
            return;
        }
        else if (function_name == "ceil") {
            if (call_expr->arguments.size() > 0) {
                output << "std::ceil(";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "floor") {
            if (call_expr->arguments.size() > 0) {
                output << "std::floor(";
                generateExpression(call_expr->arguments[0].get());
                output << ")";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "bin" || function_name == "oct" || function_name == "hex") {
            if (call_expr->arguments.empty()) { output << "std::string(\"0\")"; return; }
            useRuntime();
            output << "pycpp::to_base(";
            generateExpression(call_expr->arguments[0].get());
            output << (function_name == "bin" ? ", 2, \"0b\")"
                     : function_name == "oct" ? ", 8, \"0o\")" : ", 16, \"0x\")");
            return;
        }
        else if (function_name == "chr") {
            require("string");
            output << "std::string(1, static_cast<char>(";
            if (call_expr->arguments.empty()) output << "0";
            else generateExpression(call_expr->arguments[0].get());
            output << "))";
            return;
        }
        else if (function_name == "ord") {
            if (call_expr->arguments.empty()) { output << "0"; return; }
            useRuntime();
            output << "pycpp::ord(";
            generateExpression(call_expr->arguments[0].get());
            output << ")";
            return;
        }
        else if (function_name == "range") {   // range() used as a value (loops never get here)
            useRuntime();
            require("vector");
            output << "pycpp::range(";
            for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                if (i > 0) output << ", ";
                generateExpression(call_expr->arguments[i].get());
            }
            output << ")";
            return;
        }
        else if (function_name == "sorted" && (keywordValue(call_expr, "key") || keywordValue(call_expr, "reverse"))) {   /* fix.py2:sorted-key */
            require("algorithm");
            Expr* key = keywordValue(call_expr, "key");
            Expr* rev = keywordValue(call_expr, "reverse");
            Expr* iter = (!call_expr->arguments.empty() && !isKeywordArg(call_expr->arguments[0].get()))
                             ? call_expr->arguments[0].get() : nullptr;
            if (!iter) { output << "std::vector<int>()"; return; }
            output << lambdaCapture() << "() { auto tmp = " << listLiteralPrefix(iter);
            generateExpression(iter);
            output << "; auto pycpp_key = ";
            if (!key) output << "[](const auto& x) -> const auto& { return x; }";
            else if (auto key_id = dynamic_cast<Identifier*>(key); key_id && key_id->name == "len")
                output << "[](const auto& x) { return static_cast<int>(x.size()); }";
            else generateExpression(key);
            output << "; bool pycpp_rev = ";
            if (rev) generateExpression(rev); else output << "false";
            useRuntime();   // pycpp::unconst
            output << "; std::stable_sort(tmp.begin(), tmp.end(), [&](const auto& a, const auto& b) { "
                      "return pycpp_rev ? pycpp_key(pycpp::unconst(b)) < pycpp_key(pycpp::unconst(a)) "
                      ": pycpp_key(pycpp::unconst(a)) < pycpp_key(pycpp::unconst(b)); }); return tmp; }()";
            return;
        }
        else if (function_name == "sorted") {
            if (call_expr->arguments.size() > 0) {
                useRuntime();   // as_list: sorted("cab") is a list, as in Python
                output << lambdaCapture() << "() { auto tmp = pycpp::as_list(";
                generateIterable(call_expr->arguments[0].get());
                output << "); std::sort(tmp.begin(), tmp.end()); return tmp; }()";
            }
            else {
                output << "std::vector<int>()";
            }
            return;
        }
        else if (function_name == "reversed") {
            if (call_expr->arguments.size() > 0) {
                useRuntime();
                output << lambdaCapture() << "() { auto tmp = pycpp::as_list(";
                generateIterable(call_expr->arguments[0].get());
                output << "); std::reverse(tmp.begin(), tmp.end()); return tmp; }()";
            }
            else {
                output << "std::vector<int>()";
            }
            return;
        }
        else if (function_name == "enumerate") {
            if (call_expr->arguments.size() > 0) {
                output << lambdaCapture() << "() { auto&& container =  ";
                generateIterable(call_expr->arguments[0].get());
                output << "; std::vector<std::pair<int, std::decay_t<decltype(*container.begin())>>> result; ";
                {   /* fix.py2:enumerate */
                    Expr* pycpp_start = argOrKeyword(call_expr, 1, "start");
                    output << "int index = ";
                    if (pycpp_start) generateExpression(pycpp_start); else output << "0";
                }
                output << "; for(auto& elem : container) { result.push_back({index++, elem}); } return result; }()";
            }
            else {
                output << "std::vector<std::pair<int, int>>()";
            }
            return;
        }
        else if (function_name == "zip" && call_expr->arguments.size() == 2) {
            output << lambdaCapture() << "() { auto&& pycpp_a = ";
            generateIterable(call_expr->arguments[0].get());
            output << "; auto&& pycpp_b = ";
            generateIterable(call_expr->arguments[1].get());
            output << "; std::vector<std::pair<std::decay_t<decltype(*pycpp_a.begin())>, "
                      "std::decay_t<decltype(*pycpp_b.begin())>>> pycpp_r; "
                      "auto pycpp_ia = pycpp_a.begin(); auto pycpp_ib = pycpp_b.begin(); "
                      "for (; pycpp_ia != pycpp_a.end() && pycpp_ib != pycpp_b.end(); ++pycpp_ia, ++pycpp_ib) "
                      "pycpp_r.push_back({*pycpp_ia, *pycpp_ib}); return pycpp_r; }()";
            return;
        }
        else if (function_name == "zip" && call_expr->arguments.size() >= 3 && !isKeywordArg(call_expr->arguments.back().get())) {   /* fix.py2:zip */
            const size_t n = call_expr->arguments.size();
            output << lambdaCapture() << "() { ";
            for (size_t i = 0; i < n; ++i) {
                output << "auto&& pycpp_z" << i << " = ";
                generateIterable(call_expr->arguments[i].get());
                output << "; ";
            }
            output << "std::vector<std::tuple<";
            for (size_t i = 0; i < n; ++i) output << (i ? ", " : "") << "std::decay_t<decltype(*pycpp_z" << i << ".begin())>";
            output << ">> pycpp_r; ";
            for (size_t i = 0; i < n; ++i) output << "auto pycpp_i" << i << " = pycpp_z" << i << ".begin(); ";
            output << "for (; ";
            for (size_t i = 0; i < n; ++i) output << (i ? " && " : "") << "pycpp_i" << i << " != pycpp_z" << i << ".end()";
            output << "; ";
            for (size_t i = 0; i < n; ++i) output << (i ? ", " : "") << "++pycpp_i" << i;
            output << ") pycpp_r.push_back(std::make_tuple(";
            for (size_t i = 0; i < n; ++i) output << (i ? ", " : "") << "*pycpp_i" << i;
            output << ")); return pycpp_r; }()";
            return;
        }
        else if (function_name == "zip") {
            if (call_expr->arguments.size() > 0) {
                output << lambdaCapture() << "() { ";
                // Simplified zip implementation
                output << "/* zip() takes exactly two arguments */ ";
                output << "return std::vector<std::tuple<>>(); }()";
            }
            else {
                output << "std::vector<std::tuple<>>()";
            }
            return;
        }
        else if (function_name == "map") {
            if (call_expr->arguments.size() >= 2) {
                output << lambdaCapture() << "() { auto&& container =  ";
                generateIterable(call_expr->arguments[1].get());
                output << "; std::vector<decltype(";
                generateExpression(call_expr->arguments[0].get());
                output << "(*container.begin()))> result; ";
                output << "for(auto& elem : container) { result.push_back(";
                generateExpression(call_expr->arguments[0].get());
                output << "(elem)); } return result; }()";
            }
            else {
                output << "std::vector<int>()";
            }
            return;
        }
        else if (function_name == "filter") {
            if (call_expr->arguments.size() >= 2) {
                output << lambdaCapture() << "() { auto&& container =  ";
                generateIterable(call_expr->arguments[1].get());
                output << "; std::vector<std::decay_t<decltype(*container.begin())>> result; ";
                output << "for(auto& elem : container) { if(";
                generateExpression(call_expr->arguments[0].get());
                output << "(elem)) result.push_back(elem); } return result; }()";
            }
            else {
                output << "std::vector<int>()";
            }
            return;
        }
        else if (function_name == "divmod") {
            if (call_expr->arguments.size() >= 2) {
                useRuntime();   // fix.py5:divmod: floor division and modulo, as in Python (C++ truncates)
                output << "std::make_pair(pycpp::floordiv(";
                generateExpression(call_expr->arguments[0].get());
                output << ", ";
                generateExpression(call_expr->arguments[1].get());
                output << "), pycpp::mod(";
                generateExpression(call_expr->arguments[0].get());
                output << ", ";
                generateExpression(call_expr->arguments[1].get());
                output << "))";
            }
            else {
                output << "std::make_pair(0, 0)";
            }
            return;
        }
        else if (function_name == "randint" && call_expr->arguments.size() >= 2) {
            useRuntime();   // inclusive on both ends, like Python
            output << "pycpp::randint(";
            generateExpression(call_expr->arguments[0].get());
            output << ", ";
            generateExpression(call_expr->arguments[1].get());
            output << ")";
            return;
        }
        else if (function_name == "choice" && call_expr->arguments.size() == 1) {
            useRuntime();
            output << lambdaCapture() << "() { auto&& pycpp_c = ";
            generateExpression(call_expr->arguments[0].get());
            output << "; return pycpp_c[pycpp::randint(0, static_cast<int>(pycpp_c.size()) - 1)]; }()";
            return;
        }
        else if (function_name == "randint") {
            if (call_expr->arguments.size() >= 2) {
                output << lambdaCapture() << "() { return rand() % (";
                generateExpression(call_expr->arguments[1].get());
                output << " - ";
                generateExpression(call_expr->arguments[0].get());
                output << ") + ";
                generateExpression(call_expr->arguments[0].get());
                output << "; }()";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "choice") {
            if (call_expr->arguments.size() > 0) {
                output << lambdaCapture() << "() { auto&& container =  ";
                generateExpression(call_expr->arguments[0].get());
                output << "; return container[rand() % container.size()]; }()";
            }
            else {
                output << "0";
            }
            return;
        }
        else if (function_name == "shuffle") {
            if (call_expr->arguments.size() > 0) {
                output << lambdaCapture() << "() { auto& pycpp_s = ";   // fix.py5:shuffle: in place, as in Python
                generateExpression(call_expr->arguments[0].get());
                output << "; std::shuffle(pycpp_s.begin(), pycpp_s.end(), std::mt19937(std::random_device{}())); }()";
            }
            else {
                output << "std::vector<int>()";
            }
            return;
        }
        else if (function_name == "mem.alloc" || function_name == "malloc") {
            output << "static_cast<int*>(malloc(";
            if (call_expr->arguments.size() > 0) {
                generateExpression(call_expr->arguments[0].get());
                output << " * sizeof(int)";
            }
            output << "))";
            return;
        }
        else if (function_name == "mem.free" || function_name == "free") {
            output << "free(";
            if (call_expr->arguments.size() > 0) {
                generateExpression(call_expr->arguments[0].get());
            }
            output << ")";
            return;
        }

        // Handle member function calls (non-built-in)
        if (auto member_access = dynamic_cast<MemberAccess*>(call_expr->callee.get())) {
            std::string method = member_access->member;

            // super().method(args) -> Base::method(args)
            if (isSuperCall(member_access->object.get()) && current_class) {
                output << current_class->base_class << "::"
                       << (method == "__init__" ? current_class->base_class : method) << "(";
                for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                    if (i > 0) output << ", ";
                    generateExpression(call_expr->arguments[i].get());
                }
                output << ")";
                return;
            }

            // Class.method(args): a @staticmethod called through the class name
            if (auto cls_id = dynamic_cast<Identifier*>(member_access->object.get());
                cls_id && !lookupVar(cls_id->name) && !isLambdaParam(cls_id) && pycpp::hasClass(cls_id->name)) {
                output << cls_id->name << "::" << method << "(";
                for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                    if (i > 0) output << ", ";
                    generateExpression(call_expr->arguments[i].get());
                }
                output << ")";
                return;
            }

            // Python methods of str/list/dict/set -> runtime helpers with Python semantics.
            // An object known to be a class keeps its own methods.
            if (method == "sort" && !isUserObject(member_access->object.get()) &&   /* fix.py3:sort-cg */
                (keywordValue(call_expr, "key") || keywordValue(call_expr, "reverse"))) {
                require("algorithm");
                useRuntime();
                Expr* sort_key = keywordValue(call_expr, "key");
                Expr* sort_rev = keywordValue(call_expr, "reverse");
                auto key_text = [&](Expr* k) -> std::string {
                    if (auto id = dynamic_cast<Identifier*>(k)) {
                        if (id->name == "len") return "[](const auto& x) { return static_cast<int>(x.size()); }";
                        if (id->name == "abs") return "[](const auto& x) { return x < 0 ? -x : x; }";
                        if (id->name == "str") return "[](const auto& x) { return pycpp::to_str(x); }";
                        if (id->name == "int") return "[](const auto& x) { return pycpp::to_int(x); }";
                        if (id->name == "float") return "[](const auto& x) { return pycpp::to_double(x); }";
                        if (id->name == "ord") return "[](const auto& x) { return static_cast<int>(x); }";
                    }
                    return exprToString(k);
                };
                output << "pycpp::sort_by(";
                generateExpression(member_access->object.get());
                output << ", ";
                if (sort_key) output << key_text(sort_key);
                else output << "[](const auto& x) -> const auto& { return x; }";
                output << ", ";
                if (sort_rev) generateExpression(sort_rev); else output << "false";
                output << ")";
                return;
            }
            if (pycpp::isBuiltinMethodName(method) && !isUserObject(member_access->object.get())) {
                useRuntime();
                output << "pycpp::py_" << method << "(" << listLiteralPrefix(member_access->object.get());
                generateExpression(member_access->object.get());
                for (auto& arg : call_expr->arguments) {
                    output << ", " << listLiteralPrefix(arg.get());   // a template cannot take a braced list
                    if (dynamic_cast<DictLiteral*>(arg.get()))       // d.update({"a": 1}): d's own type
                        output << "std::remove_cvref_t<decltype(" << exprToString(member_access->object.get()) << ")>";
                    generateExpression(arg.get());
                }
                output << ")";
                return;
            }

            bool arrow = isPointerExpr(member_access->object.get());   // [fix.py] handles chains too
            if (auto ident = dynamic_cast<Identifier*>(member_access->object.get())) {
                if (ident->name == "this") arrow = true;
            }

            auto object_id = dynamic_cast<Identifier*>(member_access->object.get());
            Type* object_type = object_id ? lookupVar(object_id->name) : nullptr;
            if (object_id && object_id->name == "self" && current_class) {
                output << "this";                                   // self.method(): this->method()
            }
            else if (object_id && isLambdaParam(object_id)) {
                useRuntime();                                       // lambda e: e.score()
                output << "pycpp::member_of(" << object_id->name << ")";
                arrow = false;
            }
            else if (object_type && object_type->is_const && !arrow && isUserObject(object_id)) {
                // v: const &Vec2 -> v.length(): PyCPP methods are not const (Python has no const);
                // `const` promises the function does not change v's fields, which stays checked
                useRuntime();   // <type_traits>
                output << "const_cast<std::remove_cvref_t<decltype(" << object_id->name << ")>&>("
                       << object_id->name << ")";
            }
            else {
                generateObjectOperand(member_access->object.get());
            }
            output << (arrow ? "->" : ".") << method << "(";
            for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
                if (i > 0) output << ", ";
                generateExpression(call_expr->arguments[i].get());
            }
            output << ")";
            return;
        }

        // Regular function call
        generateExpression(call_expr->callee.get());
        output << "(";
        for (size_t i = 0; i < call_expr->arguments.size(); ++i) {
            generateExpression(call_expr->arguments[i].get());
            if (i < call_expr->arguments.size() - 1) {
                output << ", ";
            }
        }
        output << ")";
        return;
    }

    // Handle UnaryOp
    if (auto unary_op = dynamic_cast<UnaryOp*>(expr)) {
        visit(*unary_op);
        return;
    }

    // Handle TernaryOp
    if (auto ternary_op = dynamic_cast<TernaryOp*>(expr)) {
        visit(*ternary_op);
        return;
    }

    // Handle NoneLiteral
    if (auto none_lit = dynamic_cast<NoneLiteral*>(expr)) {
        visit(*none_lit);
        return;
    }

    // a < b < c: each operand once, left to right, stopping at the first false comparison.
    // The comparisons themselves are generated like ordinary ones, on named temporaries.
    if (auto chain = dynamic_cast<ChainedComparison*>(expr)) {
        // Simple operands: no lambda needed (MSVC cannot name nested identical lambdas, C2011)
        bool all_pure = true;
        for (auto& operand : chain->operands) if (!isPureOperand(operand.get())) all_pure = false;
        if (all_pure) {
            output << "(";
            for (size_t i = 0; i < chain->ops.size(); ++i) {
                if (i > 0) output << " && ";
                output << "(";
                generateExpression(chain->operands[i].get());
                output << " " << chain->ops[i] << " ";
                generateExpression(chain->operands[i + 1].get());
                output << ")";
            }
            output << ")";
            return;
        }
        output << "(" << lambdaCapture() << "() -> bool { ";
        auto temp = [&](size_t i) {
            const std::string name = "pycpp_cmp" + std::to_string(i);
            // a string literal is compared as a str, not as a char pointer
            if (dynamic_cast<StringLiteral*>(chain->operands[i].get())) {
                require("string");
                output << "const std::string " << name << " = ";
            }
            else {
                output << "auto&& " << name << " = ";
            }
            generateExpression(chain->operands[i].get());
            output << "; ";
        };
        temp(0);
        for (size_t i = 0; i < chain->ops.size(); ++i) {
            temp(i + 1);
            BinaryOp compare;
            compare.op = chain->ops[i];
            auto left = std::make_unique<Identifier>();
            left->name = "pycpp_cmp" + std::to_string(i);
            auto right = std::make_unique<Identifier>();
            right->name = "pycpp_cmp" + std::to_string(i + 1);
            compare.left = std::move(left);
            compare.right = std::move(right);
            const bool last = i + 1 == chain->ops.size();
            output << (last ? "return " : "if (!");
            generateExpression(&compare);
            output << (last ? "; " : ") return false; ");
        }
        output << "}())";
        return;
    }

    // Enhanced BinaryOp handling for Pythonic operators
    if (auto bin_op = dynamic_cast<BinaryOp*>(expr)) {
        // C++ cannot add two raw string-literal arrays. Convert the left literal
        // to std::string so chains such as "a" + "b" + "c" compile correctly.
        // Nested additions are handled recursively by this same branch.
        if (bin_op->op == "+" &&
            dynamic_cast<StringLiteral*>(bin_op->left.get()) &&
            dynamic_cast<StringLiteral*>(bin_op->right.get())) {
            output << "std::string(";
            generateExpression(bin_op->left.get());
            output << ") + ";
            generateExpression(bin_op->right.get());
            return;
        }
        // xs[1:3] = [7, 8, 9]: replace a slice (its length may change when the step is 1)
        if (bin_op->op == "=") {
            auto target = dynamic_cast<CallExpr*>(bin_op->left.get());
            auto slice = target && target->is_subscript && target->arguments.size() == 1
                ? dynamic_cast<SliceExpr*>(target->arguments[0].get()) : nullptr;
            if (slice) {
                useRuntime();
                output << "pycpp::slice_assign(";
                generateObjectOperand(target->callee.get());
                output << ", ";
                generateSliceBounds(slice);
                output << ", " << listLiteralPrefix(bin_op->right.get());
                generateExpression(bin_op->right.get());
                output << ")";
                return;
            }
        }

        // Python sequence operations (marked by the analyzer): runtime helpers, since
        // std::vector has no + or *, and "-" * 3 would be pointer arithmetic in C++
        if (bin_op->seq_op == "or_value" || bin_op->seq_op == "and_value") {
            useRuntime();
            output << lambdaCapture() << "() { ";
            if (bin_op->seq_type == "std::string") output << "std::string";
            else output << "auto";
            output << " pycpp_v = " << listLiteralPrefix(bin_op->left.get());
            generateExpression(bin_op->left.get());
            output << "; if (" << (bin_op->seq_op == "or_value" ? "" : "!")
                   << "pycpp::to_bool(pycpp_v)) return pycpp_v; return decltype(pycpp_v)("
                   << listLiteralPrefix(bin_op->right.get());
            generateExpression(bin_op->right.get());
            output << "); }()";
            return;
        }
        if (!bin_op->seq_op.empty()) {
            useRuntime();
            // A list literal operand needs a type to be passed to a template
            auto operand = [&](Expr* e) {
                if (dynamic_cast<ListLiteral*>(e))
                    output << (bin_op->seq_type.rfind("std::vector<", 0) == 0 ? cppTypeText(bin_op->seq_type)
                                                                               : listLiteralPrefix(e));
                generateExpression(e);
            };
            const bool count_first = bin_op->seq_op == "rrepeat";
            if (bin_op->seq_op == "set") {
                static const std::map<std::string, std::string> names = {
                    {"&", "intersection"}, {"|", "union_"}, {"-", "difference"}, {"^", "symmetric_difference"},
                    {"<=", "issubset"}, {">=", "issuperset"}, {"<", "is_proper_subset"}, {">", "is_proper_superset"} };
                output << "pycpp::py_" << names.at(bin_op->op) << "(";
                generateExpression(bin_op->left.get());
                output << ", ";
                generateExpression(bin_op->right.get());
                output << ")";
            }
            else if (bin_op->seq_op == "concat") {
                output << "pycpp::seq_concat(";
                operand(bin_op->left.get());
                output << ", ";
                operand(bin_op->right.get());
                output << ")";
            }
            else if (bin_op->seq_op == "repeat" || bin_op->seq_op == "rrepeat") {   // sequence first
                output << "pycpp::seq_repeat(";
                operand(count_first ? bin_op->right.get() : bin_op->left.get());
                output << ", ";
                generateExpression(count_first ? bin_op->left.get() : bin_op->right.get());
                output << ")";
            }
            else if (bin_op->seq_op == "extend") {               // xs += ys
                output << "pycpp::seq_extend(";
                generateExpression(bin_op->left.get());
                output << ", ";
                operand(bin_op->right.get());
                output << ")";
            }
            else {                                               // s *= 3
                generateExpression(bin_op->left.get());
                output << " = pycpp::seq_repeat(";
                generateExpression(bin_op->left.get());
                output << ", ";
                generateExpression(bin_op->right.get());
                output << ")";
            }
            return;
        }
        // x is None / x is not None: a null pointer test. Otherwise `is` asks whether both
        // sides are the same object: equal pointers, or the same variable.
        if (bin_op->op == "is" || bin_op->op == "is not") {
            const bool negate = bin_op->op == "is not";
            auto isNone = [](Expr* e) {
                if (dynamic_cast<NoneLiteral*>(e)) return true;
                auto id = dynamic_cast<Identifier*>(e);
                return id && id->name == "None";
            };
            Expr* subject = isNone(bin_op->right.get()) ? bin_op->left.get()
                          : isNone(bin_op->left.get()) ? bin_op->right.get() : nullptr;
            if (subject) {
                output << "(";
                generateExpression(subject);
                output << (negate ? " != nullptr)" : " == nullptr)");
                return;
            }
            useRuntime();
            output << (negate ? "!pycpp::is_same_object(" : "pycpp::is_same_object(");
            generateExpression(bin_op->left.get());
            output << ", ";
            generateExpression(bin_op->right.get());
            output << ")";
            return;
        }

        if (bin_op->op == "in" || bin_op->op == "not in") {
            useRuntime();
            output << (bin_op->op == "in" ? "pycpp::contains(" : "!pycpp::contains(");
            if (auto in_list = dynamic_cast<ListLiteral*>(bin_op->right.get()); in_list && in_list->element_type.empty())
                output << "std::vector";
            generateExpression(bin_op->right.get());
            output << ", ";
            generateExpression(bin_op->left.get());
            output << ")";
            return;
        }

        std::unordered_map<std::string, std::string> operator_map = {
            {"and", "&&"},
            {"or", "||"},
            {"not in", "!="}, // Simplified
            {"in", "=="},     // Simplified
        };

        auto it = operator_map.find(bin_op->op);
        if (it != operator_map.end()) {
            output << "(";
            generateExpression(bin_op->left.get());
            output << " " << it->second << " ";
            generateExpression(bin_op->right.get());
            output << ")";
            return;
        }

        if (bin_op->op == "/" || bin_op->op == "//" || bin_op->op == "%" || bin_op->op == "**") {
            useRuntime();
            output << (bin_op->op == "/"  ? "pycpp::truediv("
                     : bin_op->op == "//" ? "pycpp::floordiv("
                     : bin_op->op == "%"  ? "pycpp::mod(" : "pycpp::power(");
            // 2 ** -1 is 0.5 in Python: a negative literal exponent makes the power a float
            const bool float_power = bin_op->op == "**" && isNegativeIntLiteral(bin_op->right.get());
            if (float_power) output << "static_cast<double>(";
            generateExpression(bin_op->left.get());
            if (float_power) output << ")";
            output << ", ";
            generateExpression(bin_op->right.get());
            output << ")";
            return;
        }

        if (bin_op->op == "//=" || bin_op->op == "%=" || bin_op->op == "**=") {
            // `x //= y` must not be emitted as-is: in C++ that starts a comment
            useRuntime();
            generateExpression(bin_op->left.get());
            output << " = "
                   << (bin_op->op == "//=" ? "pycpp::floordiv("
                       : bin_op->op == "%=" ? "pycpp::mod(" : "pycpp::power(");
            generateExpression(bin_op->left.get());
            output << ", ";
            generateExpression(bin_op->right.get());
            output << ")";
            return;
        }

        // Handle compound assignments
        if (bin_op->op == "+=" || bin_op->op == "-=" || bin_op->op == "*=" ||
            bin_op->op == "/=" || bin_op->op == "%=" || bin_op->op == "&=" ||
            bin_op->op == "|=" || bin_op->op == "^=" || bin_op->op == "<<=" ||
            bin_op->op == ">>=" || bin_op->op == "**=" || bin_op->op == "//=") {

            if (auto sub = dynamic_cast<CallExpr*>(bin_op->left.get()); sub && sub->is_subscript)
                subscript_update = true;   // obj[i] += v on a class goes through __getitem__/__setitem__
            generateExpression(bin_op->left.get());
            output << " " << bin_op->op << " ";
            generateExpression(bin_op->right.get());
            return;
        }

        // Enhanced operator handling with special case for member assignments
        if (bin_op->op == "-=" || bin_op->op == "+=" || bin_op->op == "*=" || bin_op->op == "/=") {
            // Generate compound assignment directly without parentheses
            generateExpression(bin_op->left.get());
            output << " " << bin_op->op << " ";
            generateExpression(bin_op->right.get());
        }
        else if (bin_op->op == "=") {
            // Special handling for member assignments in constructors
            if (auto member_access = dynamic_cast<MemberAccess*>(bin_op->left.get())) {
                if (auto ident = dynamic_cast<Identifier*>(member_access->object.get())) {
                    if (ident->name == "self" && current_class) {
                        // Convert self.member = value to this->member = value
                        // This handles the case where we have self.name = name in constructors
                        output << "this->" << member_access->member << " = ";
                        generateExpression(bin_op->right.get());
                        return; // Early return to avoid extra parentheses
                    }
                    // [fix.py] Any other object: the member-access generator picks '.' or '->'
                    generateExpression(member_access);
                    output << " = ";
                    generateExpression(bin_op->right.get());
                    return;
                }
            }

            // Also handle the case where we have direct member variable declarations
            // that get parsed as assignments in the constructor body
            if (auto ident = dynamic_cast<Identifier*>(bin_op->left.get())) {
                // Check if this identifier shadows a member variable
                if (current_class && current_function && current_function->name == "__init__" &&
                    !lookupVar(ident->name) && pycpp::hasMember(current_class->name, ident->name)) {
                    // In constructor context, check if this might be a member assignment
                    // This is a heuristic - we assume parameter names might shadow member names
                    output << "this->" << ident->name << " = ";
                    generateExpression(bin_op->right.get());
                    return; // Early return
                }
            }

            // Regular assignment
            bool needs_parens = !dynamic_cast<Identifier*>(bin_op->left.get()) &&
                !dynamic_cast<MemberAccess*>(bin_op->left.get()) &&
                !dynamic_cast<CallExpr*>(bin_op->left.get()) &&
                !(dynamic_cast<UnaryOp*>(bin_op->left.get()) &&
                  static_cast<UnaryOp*>(bin_op->left.get())->op == "*");

            if (needs_parens) output << "(";
            if (auto sub = dynamic_cast<CallExpr*>(bin_op->left.get()); sub && sub->is_subscript)
                subscript_write = true;   // d[k] = v inserts into a dict
            generateExpression(bin_op->left.get());
            if (needs_parens) output << ")";

            output << " " << bin_op->op << " ";
            generateExpression(bin_op->right.get());
        }
        else {
            // Regular binary operation - wrap in parentheses for safety
            output << "(";
            generateExpression(bin_op->left.get());
            output << " " << bin_op->op << " ";
            generateExpression(bin_op->right.get());
            output << ")";
        }
        return;
    }

    if (auto ident = dynamic_cast<Identifier*>(expr)) {
        // `self` used as a value (passed, returned, compared) is the object itself; `&self`
        // gives the pointer. (self.x and self.f() use this-> and are handled where they occur.)
        if (ident->name == "self" && current_class) {
            output << "(*this)";
        }
        else if (builtin_named_globals.count(ident->name) && !module_namespace.empty() && !isLocalName(ident->name)) {
            // a module variable named like a C library function (log, round, ...): qualified, as
            // main() sees both through `using namespace`
            output << module_namespace << "::" << ident->name;
        }
        else {
            output << ident->name;
        }
    }
    else if (auto int_lit = dynamic_cast<IntLiteral*>(expr)) {
        output << intLiteralText(int_lit->value);
    }
    else if (auto float_lit = dynamic_cast<FloatLiteral*>(expr)) {
        output << formatDouble(float_lit->value);
    }
    else if (auto str_lit = dynamic_cast<StringLiteral*>(expr)) {
        output << "\"" << cppEscape(str_lit->value) << "\"";
    }
    else if (auto bool_lit = dynamic_cast<BoolLiteral*>(expr)) {
        output << (bool_lit->value ? "true" : "false");
    }
    // Enhanced member access handling for both objects and modules
    else if (auto member_access = dynamic_cast<MemberAccess*>(expr)) {
        // Direction.UP -> Direction::UP;  d.name -> "UP";  d.value -> its integer
        if (auto en = dynamic_cast<Identifier*>(member_access->object.get());
            en && pycpp::isEnum(en->name) && !lookupVar(en->name)) {
            output << en->name << "::" << member_access->member;
            return;
        }
        if ((member_access->member == "name" || member_access->member == "value") &&
            (member_access->enum_property || !enumTypeOf(member_access->object.get()).empty())) {
            if (member_access->member == "name") {
                require("string");
                output << "std::string(pycpp_enum_name(";
                generateExpression(member_access->object.get());
                output << "))";
            }
            else {
                output << "static_cast<long long>(";
                generateExpression(member_access->object.get());
                output << ")";
            }
            return;
        }
        // Module access (greetings.hello, graphics.shapes.PI, alias.fn): the generated
        // headers declare plain functions, so only the member name is emitted.
        if (isModuleExpr(member_access->object.get())) {
            const std::string module_ns = moduleNamespaceOf(member_access->object.get());
            if (!module_ns.empty()) output << module_ns << "::";
            output << member_access->member;
            return;
        }

        // Original handling for object member access
        if (auto ident = dynamic_cast<Identifier*>(member_access->object.get())) {
            if (ident->name == "self" && current_class) {
                // In class context, convert self.member to this->member
                output << "this->" << member_access->member;
            }
            else if (ident->name == "this") {
                // Handle 'this' directly - use -> for member access
                output << "this->" << member_access->member;
            }
            else if (isLambdaParam(ident)) {
                useRuntime();   // lambda e: e.hp, whatever e is (value, *T, box[T])
                output << "pycpp::member_of(" << ident->name << ")." << member_access->member;
            }
            else if (isPointerExpr(ident)) {
                // Pointer variable: obj->member
                generateExpression(member_access->object.get());
                output << "->" << member_access->member;
            }
            else {
                // For regular objects, use dot operator
                generateExpression(member_access->object.get());
                output << "." << member_access->member;
            }
        }
        else {
            // [fix.py] Chained / complex objects: '->' whenever the object is itself a pointer
            generateObjectOperand(member_access->object.get());
            output << (isPointerExpr(member_access->object.get()) ? "->" : ".")
                   << member_access->member;
        }
    }
    else if (auto list_lit = dynamic_cast<ListLiteral*>(expr); list_lit && !list_lit->element_type.empty()) {
        useRuntime();   // [box[A](), box[B]()]: moved into the vector, not copied from an initializer list
        output << "pycpp::move_list<" << cppTypeText(list_lit->element_type) << ">(";
        for (size_t i = 0; i < list_lit->elements.size(); ++i) {
            if (i > 0) output << ", ";
            generateExpression(list_lit->elements[i].get());
        }
        output << ")";
    }
    else if (auto dict_lit = dynamic_cast<DictLiteral*>(expr); dict_lit && !dict_lit->value_type.empty()) {
        useRuntime();
        const std::string k = cppTypeText(dict_lit->key_type), v = cppTypeText(dict_lit->value_type);
        output << "pycpp::move_dict<" << k << ", " << v << ">(";
        for (size_t i = 0; i < dict_lit->items.size(); ++i) {
            if (i > 0) output << ", ";
            output << "std::pair<" << k << ", " << v << ">(";
            generateExpression(dict_lit->items[i].first.get());
            output << ", ";
            generateExpression(dict_lit->items[i].second.get());
            output << ")";
        }
        output << ")";
    }
    else if (auto list_lit = dynamic_cast<ListLiteral*>(expr)) {
        output << "{";
        for (size_t i = 0; i < list_lit->elements.size(); ++i) {
            generateExpression(list_lit->elements[i].get());
            if (i < list_lit->elements.size() - 1) {
                output << ", ";
            }
        }
        output << "}";
    }
    else if (auto dict_lit = dynamic_cast<DictLiteral*>(expr)) {
        output << "{";
        for (size_t i = 0; i < dict_lit->items.size(); ++i) {
            output << "{";
            generateExpression(dict_lit->items[i].first.get());
            output << ", ";
            generateExpression(dict_lit->items[i].second.get());
            output << "}";
            if (i < dict_lit->items.size() - 1) {
                output << ", ";
            }
        }
        output << "}";
    }
    else {
        output << "/* expression */";
    }
}

// ===== Visitor Pattern Implementations =====

void CodeGenerator::visit(Program& node) {
    for (auto& stmt : node.statements) {
        stmt->accept(*this);
    }
}

void CodeGenerator::visit(FunctionDef& node) {
    generateFunction(&node);
}

void CodeGenerator::visit(ClassDef& node) {
    generateClass(&node);
}

void CodeGenerator::visit(StructDef& node) {
    output << getIndent() << "struct " << node.name << " {\n";
    indent();
    for (auto& field : node.fields) {
        output << getIndent();
        generateType(field->type.get());
        output << " " << field->var_name;
        if (field->value) {
            output << " = ";
            generateExpression(field->value.get());
        }
        output << ";\n";
    }
    if (!node.methods.empty()) {
        // Methods are generated like a class's (`self` is `this`). There is no constructor,
        // so the struct stays an aggregate: V(1.0, 2.0) fills the fields in order.
        ClassDef shell;
        shell.name = node.name;
        ClassDef* previous_class = current_class;
        current_class = &shell;
        for (auto& method : node.methods) {
            output << "\n";
            generateFunction(method.get());
        }
        generateOperatorMethods(node.name, node.methods);
        for (auto& method : node.methods) {
            if (method->name != "__str__") continue;
            if (method->line > 0 && pycpp::lineDirectives() && !pycpp::source().name.empty())   // debugger: def __str__
                output << "\n#line " << method->line << " \"" << cppEscape(pycpp::source().name) << "\"";
            output << "\n" << getIndent() << "friend std::ostream& operator<<(std::ostream& os, const " << node.name
                   << "& self) { return os << const_cast<" << node.name << "&>(self).__str__(); }\n";
            break;
        }
        current_class = previous_class;
    }
    dedent();
    output << getIndent() << "};\n";
}

// C++ operators for the Python special methods of a class or struct: v + w calls
// v.__add__(w), -v calls v.__neg__(), 2.0 * v calls v.__rmul__(2.0), v += w calls
// v.__iadd__(w) (or v = v.__add__(w)), and so on. They are const (through a const_cast, as
// PyCPP methods are not), so they also work on `const &T` parameters.
void CodeGenerator::generateOperatorMethods(const std::string& type_name,
                                            const std::vector<std::unique_ptr<FunctionDef>>& methods) {
    static const std::vector<std::pair<const char*, const char*>> binary = {
        {"__add__", "+"}, {"__sub__", "-"}, {"__mul__", "*"}, {"__truediv__", "/"}, {"__mod__", "%"},
        {"__eq__", "=="}, {"__ne__", "!="}, {"__lt__", "<"}, {"__le__", "<="}, {"__gt__", ">"},
        {"__ge__", ">="}, {"__and__", "&"}, {"__or__", "|"}, {"__xor__", "^"} };
    static const std::vector<std::pair<const char*, const char*>> unary = {
        {"__neg__", "-"}, {"__pos__", "+"}, {"__invert__", "~"} };
    std::map<std::string, FunctionDef*> by_name;
    for (auto& m : methods) by_name[m->name] = m.get();
    auto params = [](FunctionDef* f) {
        std::vector<const Parameter*> out;
        for (auto& p : f->parameters) if (p.name != "self") out.push_back(&p);
        return out;
    };
    auto typeText = [&](Type* t) {
        std::ostringstream saved;
        saved.swap(output);
        if (t) generateType(t); else output << "auto";
        std::string text = output.str();
        output.swap(saved);
        return text;
    };
    const std::string self = "const_cast<" + type_name + "*>(this)";
    bool any = false;
    FunctionDef* current = nullptr;   // the special method the next operator comes from
    auto line = [&](const std::string& text) {
        if (!any) { output << "\n" << getIndent() << "// operators: Python special methods\n"; any = true; }
        // a debugger attributes the operator to its `def __add__` line, not to whatever came before
        if (current && current->line > 0 && pycpp::lineDirectives() && !pycpp::source().name.empty())
            output << "#line " << current->line << " \"" << cppEscape(pycpp::source().name) << "\"\n";
        output << getIndent() << text << "\n";
    };

    for (const auto& [dunder, op] : binary) {
        auto it = by_name.find(dunder);
        if (it == by_name.end()) continue;
        const auto ps = params(it->second);
        if (ps.size() != 1) continue;
        current = it->second;
        const std::string pt = typeText(ps[0]->type.get());
        line(std::string("auto operator") + op + "(" + pt + " other) const { return " + self + "->" + dunder +
             "(other); }");
        // a += b: __iadd__ if there is one, else a = a + b when + gives this type back
        const std::string compound = std::string(op) + "=";
        if (std::string(op).size() == 1 && std::string("+-*/%&|^").find(op) != std::string::npos) {
            const std::string inplace = std::string("__i") + (dunder + 2);
            auto ip = by_name.find(inplace);
            if (ip != by_name.end() && params(ip->second).size() == 1) {
                current = ip->second;
                line(type_name + "& operator" + compound + "(" + typeText(params(ip->second)[0]->type.get()) +
                     " other) { this->" + inplace + "(other); return *this; }");
            }
            else if (it->second->return_type && typeText(it->second->return_type.get()) == type_name) {
                line(type_name + "& operator" + compound + "(" + pt + " other) { *this = this->" + dunder +
                     "(other); return *this; }");
            }
        }
        // 2.0 * v: __rmul__ (only for another left type, so v * v stays unambiguous)
        const std::string reflected = std::string("__r") + (dunder + 2);
        auto rf = by_name.find(reflected);
        if (rf != by_name.end() && params(rf->second).size() == 1) {
            current = rf->second;
            const std::string lt = typeText(params(rf->second)[0]->type.get());
            if (lt != type_name)
                line(std::string("friend auto operator") + op + "(" + lt + " other, const " + type_name +
                     "& self) { return const_cast<" + type_name + "&>(self)." + reflected + "(other); }");
        }
    }
    for (const auto& [dunder, op] : unary) {
        auto it = by_name.find(dunder);
        if (it != by_name.end() && params(it->second).empty()) {
            current = it->second;
            line(std::string("auto operator") + op + "() const { return " + self + "->" + dunder + "(); }");
        }
    }
    if (auto it = by_name.find("__bool__"); it != by_name.end() && params(it->second).empty() && (current = it->second))
        line("explicit operator bool() const { return " + self + "->__bool__(); }");
    if (auto it = by_name.find("__call__"); it != by_name.end()) {
        current = it->second;
        std::string decl, args;
        for (const Parameter* p : params(it->second)) {
            decl += (decl.empty() ? "" : ", ") + typeText(p->type.get()) + " " + p->name;
            args += (args.empty() ? "" : ", ") + p->name;
        }
        line("decltype(auto) operator()(" + decl + ") { return this->__call__(" + args + "); }");
    }
}

// enum Direction: -> enum class Direction, plus the functions behind print(d) ("Direction.UP"),
// d.name, Direction(5) and `for d in Direction`. They are found by argument-dependent lookup,
// so they also work where the enum is imported.
void CodeGenerator::visit(EnumDef& node) {
    useRuntime();          // ValueError for Direction(99)
    require("iostream");
    require("vector");
    long long low = 0, high = 0;
    for (long long v : node.values) { low = std::min(low, v); high = std::max(high, v); }
    const bool wide = low < INT_MIN || high > INT_MAX;
    const std::string& E = node.name;
    const std::string ind = getIndent();
    output << ind << "enum class " << E << (wide ? " : long long" : " : int") << " {";
    for (size_t i = 0; i < node.members.size(); ++i)
        output << (i ? ", " : " ") << node.members[i] << " = " << node.values[i];
    output << " };\n";
    // a member with the value of an earlier one is an alias of it, as in Python
    std::vector<size_t> distinct;
    std::set<long long> seen;
    for (size_t i = 0; i < node.values.size(); ++i) if (seen.insert(node.values[i]).second) distinct.push_back(i);
    output << ind << "inline const char* pycpp_enum_name(" << E << " v) {\n"
           << ind << "    switch (v) {\n";
    for (size_t i : distinct)
        output << ind << "    case " << E << "::" << node.members[i] << ": return \"" << pycpp::unmangleKeyword(node.members[i]) << "\";\n";
    output << ind << "    }\n" << ind << "    return \"?\";\n" << ind << "}\n";
    output << ind << "inline std::ostream& operator<<(std::ostream& os, " << E << " v) { return os << \"" << E
           << ".\" << pycpp_enum_name(v); }\n";
    output << ind << "inline " << E << " pycpp_enum_from_value(" << E << ", long long v) {\n"
           << ind << "    switch (v) {\n" << ind << "   ";
    for (size_t i : distinct) output << " case " << node.values[i] << ":";
    output << " return static_cast<" << E << ">(v);\n"
           << ind << "    }\n"
           << ind << "    throw pycpp::ValueError(std::to_string(v) + \" is not a valid " << E << "\");\n"
           << ind << "}\n";
    output << ind << "inline const std::vector<" << E << ">& pycpp_enum_members(" << E << ") {\n"
           << ind << "    static const std::vector<" << E << "> all{";
    for (size_t k = 0; k < distinct.size(); ++k) output << (k ? ", " : "") << E << "::" << node.members[distinct[k]];
    output << "};\n" << ind << "    return all;\n" << ind << "}\n";
}

void CodeGenerator::visit(TemplateDef& node) {
    output << getIndent() << "template<typename " << node.type_param << ">\n";
    if (node.templated_class) {
        node.templated_class->accept(*this);
    }
    if (node.templated_function) {
        node.templated_function->accept(*this);
    }
}

void CodeGenerator::visit(ConstexprDef& node) {
    static const std::set<std::string> literal_types = {
        "int", "float", "double", "bool", "char", "int8_t", "int16_t", "int32_t", "int64_t",
        "uint8_t", "uint16_t", "uint32_t", "uint64_t" };
    auto basic = dynamic_cast<BasicType*>(node.type.get());
    const bool compile_time = basic && literal_types.count(basic->name) && isConstantExpression(node.value.get());
    output << getIndent() << (compile_time ? "constexpr " : "inline const ");
    generateType(node.type.get());
    output << " " << node.name << " = ";
    if (node.value) {
        generateExpression(node.value.get());
    }
    output << ";\n";
}

void CodeGenerator::visit(VarDecl& node) {
    generateVarDecl(&node);
    // Remember the declared type so later member accesses pick '.' or '->' correctly.
    // 'self.x' declarations are members, not locals.
    if (node.var_name.find("self.") != 0 && node.type) {
        declareVar(node.var_name, node.type.get());
    }
}

void CodeGenerator::visit(ReturnStmt& node) {
    output << getIndent() << "return";
    if (!node.value && isVoidProgramMain(current_function)) output << " 0";   // bare return in def main():
    if (!node.value && current_function && current_function->is_generator) output << " pycpp_gen_result";
    if (node.value) {
        output << " ";
        generateExpression(node.value.get());
    }
    output << ";\n";
}

void CodeGenerator::visit(PassStmt& node) {
    output << getIndent() << (node.is_ellipsis ? "// ...\n" : "// pass\n");
}

void CodeGenerator::visit(BreakStmt& node) {   /* fix.py3:break-flag */
    if (!loopFlags().empty() && !loopFlags().back().empty()) {
        output << getIndent() << "{ " << loopFlags().back() << " = true; break; }\n";
        return;
    }
    output << getIndent() << "break;\n";
}

void CodeGenerator::visit(ContinueStmt& node) {
    output << getIndent() << "continue;\n";
}

void CodeGenerator::visit(IfStmt& node) {
    output << getIndent() << "if (";
    if (node.condition) {
        generateExpression(node.condition.get());
    }
    output << ") {\n";
    indent();
    for (auto& stmt : node.then_branch) {
        generateStatement(stmt.get());
    }
    dedent();
    output << getIndent() << "}\n";

    // Handle elif branches
    for (auto& elif_pair : node.elif_branches) {
        output << getIndent() << "else if (";
        if (elif_pair.first) {
            generateExpression(elif_pair.first.get());
        }
        output << ") {\n";
        indent();
        for (auto& stmt : elif_pair.second) {
            generateStatement(stmt.get());
        }
        dedent();
        output << getIndent() << "}\n";
    }

    // FIX: Only generate else branch if this if statement actually has one
    // Don't generate else for nested if statements that don't have their own else
    if (!node.else_branch.empty()) {
        output << getIndent() << "else {\n";
        indent();
        for (auto& stmt : node.else_branch) {
            generateStatement(stmt.get());
        }
        dedent();
        output << getIndent() << "}\n";
    }
}

void CodeGenerator::visit(WhileStmt& node) {
    LoopGuard pycpp_loop_guard((std::string()));   // fix.py3:while-guard
    if (!node.else_body.empty()) {   /* fix.py2:while-cg */
        // while (true) { if (!cond) { done = true; break; } body }   if (done) { else }
        // `break` in the body skips the else block, `continue` re-tests the condition.
        static int while_else_counter = 0;
        const std::string done = "pycpp_while_done_" + std::to_string(++while_else_counter);
        output << getIndent() << "{\n";
        indent();
        output << getIndent() << "bool " << done << " = false;\n";
        output << getIndent() << "while (true) {\n";
        indent();
        output << getIndent() << "if (!(";
        if (node.condition) generateExpression(node.condition.get());
        output << ")) { " << done << " = true; break; }\n";
        for (auto& stmt : node.body) generateStatement(stmt.get());
        dedent();
        output << getIndent() << "}\n";
        output << getIndent() << "if (" << done << ") {\n";
        indent();
        pushScope();
        for (auto& stmt : node.else_body) generateStatement(stmt.get());
        popScope();
        dedent();
        output << getIndent() << "}\n";
        dedent();
        output << getIndent() << "}\n";
        return;
    }
    output << getIndent() << "while (";
    if (node.condition) {
        generateExpression(node.condition.get());
    }
    output << ") {\n";
    indent();
    for (auto& stmt : node.body) {
        generateStatement(stmt.get());
    }
    dedent();
    output << getIndent() << "}\n";
}

// for i in range(stop) / range(start, stop) / range(start, stop, step) becomes a plain
// C++ counting loop instead of materialising a std::vector first. As in Python, stop
// and step are evaluated once, before the loop starts.
void CodeGenerator::generateRangeLoop(ForStmt& node, CallExpr* call) {
    auto& args = call->arguments;
    const std::string user_var = node.var_name;   // fix.py4:range-rebind
    // `i += 10` inside `for i in range(...)` must not change the iteration, as in Python:
    // the loop then counts with a hidden variable and `i` is a copy of it
    const bool mutated = assignsToName(node.body, user_var);
    const std::string var = mutated ? "pycpp_ctr_" + user_var : user_var;

    auto literalInt = [](Expr* e, long long& out) {
        if (auto lit = dynamic_cast<IntLiteral*>(e)) {
            out = lit->value;
            return true;
        }
        if (auto un = dynamic_cast<UnaryOp*>(e)) {
            if (un->op == "-") {
                if (auto lit = dynamic_cast<IntLiteral*>(un->operand.get())) {
                    out = -static_cast<long long>(lit->value);
                    return true;
                }
            }
        }
        return false;
    };

    Expr* start_expr = args.size() >= 2 ? args[0].get() : nullptr;
    Expr* stop_expr = args.size() >= 2 ? args[1].get() : args[0].get();
    Expr* step_expr = args.size() == 3 ? args[2].get() : nullptr;

    const std::string start = start_expr ? exprToString(start_expr) : "0";
    const std::string stop = exprToString(stop_expr);

    long long ignored = 0;
    const bool stop_is_literal = literalInt(stop_expr, ignored);
    const std::string end_name = "pycpp_end_" + var;
    const std::string step_name = "pycpp_step_" + var;

    // A non-literal stop is hoisted so it is evaluated once, as in Python
    std::string init = "int " + var + " = " + start;
    if (!stop_is_literal) init += ", " + end_name + " = " + stop;
    const std::string bound = stop_is_literal ? stop : end_name;

    std::string cond, incr;
    long long step = 1;
    if (!step_expr || literalInt(step_expr, step)) {
        if (step == 0) throw std::runtime_error("range() step must not be zero");
        if (step > 0) {
            cond = var + " < " + bound;
            incr = (step == 1) ? "++" + var : var + " += " + std::to_string(step);
        }
        else {
            cond = var + " > " + bound;
            incr = (step == -1) ? "--" + var : var + " += " + std::to_string(step);
        }
    }
    else {
        // Step only known at run time: the direction is decided by its sign
        init += ", " + step_name + " = " + exprToString(step_expr);
        cond = "(" + step_name + " > 0 ? " + var + " < " + bound + " : " + var + " > " + bound + ")";
        incr = var + " += " + step_name;
    }

    output << getIndent() << "for (" << init << "; " << cond << "; " << incr << ") {\n";
    indent();
    pushScope();
    declareVar(user_var, nullptr);
    if (mutated) output << getIndent() << "int " << user_var << " = " << var << ";\n";
    for (auto& stmt : node.body) {
        generateStatement(stmt.get());
    }
    popScope();
    dedent();
    output << getIndent() << "}\n";
}

void CodeGenerator::visit(ForStmt& node) {   /* fix.py3:for-cg */
    static int for_else_counter = 0;
    if (node.else_body.empty()) {
        LoopGuard guard((std::string()));
        generateForLoop(node);
        return;
    }
    // { bool broke = false; for (...) { ... break -> { broke = true; break; } ... } if (!broke) { else } }
    const std::string flag = "pycpp_for_broke_" + std::to_string(++for_else_counter);
    output << getIndent() << "{\n";
    indent();
    output << getIndent() << "bool " << flag << " = false;\n";
    {
        LoopGuard guard(flag);
        generateForLoop(node);
    }
    output << getIndent() << "if (!" << flag << ") {\n";
    indent();
    pushScope();
    for (auto& stmt : node.else_body) generateStatement(stmt.get());
    popScope();
    dedent();
    output << getIndent() << "}\n";
    dedent();
    output << getIndent() << "}\n";
}

void CodeGenerator::generateForLoop(ForStmt& node) {
    // for i in range(...): a counting loop, no temporary vector
    if (node.var_names.size() <= 1) {
        if (auto call = dynamic_cast<CallExpr*>(node.iterable.get())) {
            auto callee = dynamic_cast<Identifier*>(call->callee.get());
            const size_t argc = call->arguments.size();
            if (callee && callee->name == "range" && !call->is_subscript &&
                call->type_args.empty() && !lookupVar("range") && argc >= 1 && argc <= 3) {
                generateRangeLoop(node, call);
                return;
            }
        }
    }

    // Preserve the iterable's element type in the loop-variable scope. In particular,
    // list[*T] must bind ptr as *T so member access emits ptr->field, not ptr.field.
    Type* loop_element_type = nullptr;
    if (node.var_names.size() <= 1 && node.iterable) {
        TypeInfo iterable_info = exprTypeInfo(node.iterable.get());
        if (iterable_info.known && iterable_info.elem) {
            loop_element_type = iterable_info.elem;
        }
    }

    pushScope();
    for (const auto& name : node.var_names) {
        declareVar(name, node.var_names.size() <= 1 ? loop_element_type : nullptr);
    }
    if (node.var_names.empty()) declareVar(node.var_name, loop_element_type);

    if (node.var_names.size() > 1) {
        // for k, v in d.items(): -> for (auto& [k, v] : d)
        output << getIndent() << "for (auto& [";
        for (size_t i = 0; i < node.var_names.size(); ++i) {
            if (i > 0) output << ", ";
            output << node.var_names[i];
        }
        output << "] : ";

        Expr* iterable = node.iterable.get();
        if (auto call = dynamic_cast<CallExpr*>(iterable)) {
            if (auto member = dynamic_cast<MemberAccess*>(call->callee.get())) {
                if (member->member == "items" && call->arguments.empty()) {
                    iterable = member->object.get();
                }
            }
        }
        generateExpression(iterable);
    }
    else if (node.over_dict_keys) {
        // for k in d: -> the keys of d
        output << getIndent() << "for (const auto& pycpp_dict_entry : ";
        generateExpression(node.iterable.get());
    }
    else {
        output << getIndent() << (assignsToName(node.body, node.var_name) ? "for (auto " : "for (auto& ")
               << node.var_name << " : ";   // fix.py4:for-rebind
        if (node.iterable) generateIterable(node.iterable.get());
    }
    output << ") {\n";
    indent();
    if (node.over_dict_keys && node.var_names.size() <= 1)
        output << getIndent() << "const auto& " << node.var_name << " = pycpp_dict_entry.first;\n";
    for (auto& stmt : node.body) {
        generateStatement(stmt.get());
    }
    dedent();
    output << getIndent() << "}\n";
    popScope();
}
// `unsafe:` only changes what PyCPP's checks allow; it has no C++ counterpart, so its
// statements are emitted in place.
void CodeGenerator::visit(UnsafeBlock& node) {
    for (auto& stmt : node.body) {
        generateStatement(stmt.get());
    }
}

void CodeGenerator::visit(ExprStmt& node) {
    output << getIndent();
    if (node.expr) {
        generateExpression(node.expr.get());
    }
    output << ";\n";
}

void CodeGenerator::visit(Block& node) {
    output << getIndent() << "{\n";
    indent();
    for (auto& stmt : node.statements) {
        generateStatement(stmt.get());
    }
    dedent();
    output << getIndent() << "}\n";
}

void CodeGenerator::visit(IntLiteral& node) {
    output << intLiteralText(node.value);
}

void CodeGenerator::visit(FloatLiteral& node) {
    output << formatDouble(node.value);
}

void CodeGenerator::visit(StringLiteral& node) {
    output << "\"" << cppEscape(node.value) << "\"";
}

void CodeGenerator::visit(BoolLiteral& node) {
    output << (node.value ? "true" : "false");
}

void CodeGenerator::visit(NoneLiteral& node) {
    output << "nullptr";
}

void CodeGenerator::visit(Identifier& node) {
    output << node.name;
}

void CodeGenerator::visit(BinaryOp& node) {
    generateExpression(&node);
}

void CodeGenerator::visit(UnaryOp& node) {
    if (node.op == "await") {
        useRuntime();
        output << "pycpp::await_(";
        generateExpression(node.operand.get());
        output << ")";
        return;
    }
    if (node.op == "not") {
        output << "!";
        generateExpression(node.operand.get());
    }
    else {
        output << node.op;
        if (dynamic_cast<UnaryOp*>(node.operand.get())) output << ' ';
        generateExpression(node.operand.get());
    }
}

void CodeGenerator::visit(TernaryOp& node) {
    output << "(";
    generateExpression(node.condition.get());
    output << " ? ";
    generateExpression(node.then_expr.get());
    output << " : ";
    generateExpression(node.else_expr.get());
    output << ")";
}

void CodeGenerator::visit(CallExpr& node) {
    generateExpression(&node);
}

void CodeGenerator::visit(ListLiteral& node) {
    generateExpression(&node);
}

void CodeGenerator::visit(DictLiteral& node) {
    generateExpression(&node);
}

void CodeGenerator::visit(MemberAccess& node) {
    generateExpression(&node);
}

void CodeGenerator::visit(BasicType& node) {
    if (node.name == "str") {
        output << "std::string";
    }
    else if (node.name == "std::string") {
        output << "std::string";
    }
    else {
        output << node.name;
    }
}

void CodeGenerator::visit(PointerType& node) {
    generateType(&node);
}

void CodeGenerator::visit(ListType& node) {
    generateType(&node);
}

void CodeGenerator::visit(DictType& node) {
    generateType(&node);
}

void CodeGenerator::visit(ImportStmt& node) {
    output << getIndent() << "// import " << node.module;
    if (!node.imports.empty()) {
        output << " (importing: ";
        for (size_t i = 0; i < node.imports.size(); ++i) {
            if (i > 0) output << ", ";
            output << node.imports[i];
        }
        output << ")";
    }
    output << "\n";

    // The actual include will be generated in generateProgram
}

void CodeGenerator::visit(UseStmt& node) {
    output << getIndent() << "// use " << node.library << "\n";
}

// ===== defer =====
// `defer stmt` becomes an RAII object, so it runs on normal exit, early return,
// break and continue, in reverse order of declaration.
void CodeGenerator::visit(DeferStmt& node) {
    useRuntime();
    output << getIndent() << "pycpp::Defer pycpp_defer_" << ++defer_counter << "([&]() {\n";
    indent(); pushScope();
    for (auto& s : node.body) generateStatement(s.get());
    popScope(); dedent();
    output << getIndent() << "});\n";
}

// del xs[i] -> pycpp::del_item(xs, i);  del xs[1:3] -> pycpp::slice_delete(xs, ...)
void CodeGenerator::visit(DelStmt& node) {
    useRuntime();
    for (auto& target : node.targets) {
        auto sub = dynamic_cast<CallExpr*>(target.get());
        if (!sub || sub->arguments.size() != 1) continue;   // rejected by the analyzer
        output << getIndent();
        if (auto slice = dynamic_cast<SliceExpr*>(sub->arguments[0].get())) {
            output << "pycpp::slice_delete(";
            generateExpression(sub->callee.get());
            output << ", ";
            generateSliceBounds(slice);
        }
        else {
            output << "pycpp::del_item(";
            generateExpression(sub->callee.get());
            output << ", ";
            generateExpression(sub->arguments[0].get());
        }
        output << ");\n";
    }
}

// ===== try / except / else / finally / raise =====
// try/except become C++ try/catch. `finally` is a pycpp::Defer object declared first, so
// it is destroyed last: it runs after the handlers, on return/break/continue, and while
// an exception propagates. `else` runs when the try body finished without throwing.
void CodeGenerator::visit(TryStmt& node) {
    useRuntime();
    const int id = ++try_counter;
    const std::string ok = "pycpp_try_ok_" + std::to_string(id);
    const bool has_else = !node.else_body.empty();

    auto emitBody = [&](const std::vector<std::unique_ptr<Stmt>>& body, const std::string& tail = "") {
        indent(); pushScope();
        for (auto& s : body) generateStatement(s.get());
        if (!tail.empty()) output << getIndent() << tail << "\n";
        popScope(); dedent();
    };

    output << getIndent() << "{\n";
    indent();

    if (!node.finally_body.empty()) {
        output << getIndent() << "pycpp::Defer pycpp_finally_" << id << "([&]() {\n";
        emitBody(node.finally_body);
        output << getIndent() << "});\n";
    }
    if (has_else) output << getIndent() << "bool " << ok << " = false;\n";

    // `try { }` with no catch is not valid C++ (a try/finally has no handlers)
    output << getIndent() << (node.handlers.empty() ? "{\n" : "try {\n");
    emitBody(node.body, has_else ? ok + " = true;" : "");
    output << getIndent() << "}\n";

    for (auto& h : node.handlers) {
        std::vector<std::string> types = h.type_names;
        if (types.empty()) types.push_back("");          // `except:` -> catch (...)
        for (const auto& type : types) {                 // except (A, B): one catch per type
            output << getIndent() << "catch (";
            if (type.empty()) {
                output << "...";
            }
            else {
                output << "const " << type << "&";
                if (!h.var_name.empty()) output << " " << h.var_name;
            }
            output << ") {\n";
            indent(); pushScope();
            if (!h.var_name.empty()) declareVar(h.var_name, nullptr);
            handler_vars.push_back(h.var_name);
            for (auto& s : h.body) generateStatement(s.get());
            handler_vars.pop_back();
            popScope(); dedent();
            output << getIndent() << "}\n";
        }
    }

    if (has_else) {
        output << getIndent() << "if (" << ok << ") {\n";
        emitBody(node.else_body);
        output << getIndent() << "}\n";
    }

    dedent();
    output << getIndent() << "}\n";
}

void CodeGenerator::visit(RaiseStmt& node) {
    useRuntime();
    output << getIndent();
    if (!node.value) {
        output << "throw;\n";                             // re-raise the exception being handled
        return;
    }
    if (auto id = dynamic_cast<Identifier*>(node.value.get())) {
        bool is_handler_var = false;
        for (const auto& v : handler_vars) if (!v.empty() && v == id->name) is_handler_var = true;
        if (is_handler_var) output << "throw;\n";         // raise e
        else output << "throw " << id->name << "();\n";   // raise MyError
        return;
    }
    output << "throw ";
    generateExpression(node.value.get());
    output << ";\n";
}

// ===== match / case =====
// A real `switch` when every pattern is an integer literal and no case body uses
// `break` (inside a switch it would mean something else); an if/else-if chain for
// everything else (strings, floats, ...).
static bool isIntPattern(Expr* e) {
    if (dynamic_cast<IntLiteral*>(e)) return true;
    auto un = dynamic_cast<UnaryOp*>(e);
    return un && un->op == "-" && dynamic_cast<IntLiteral*>(un->operand.get());
}

static bool containsBreak(const std::vector<std::unique_ptr<Stmt>>& body) {   // does not enter loops
    for (auto& s : body) {
        if (dynamic_cast<BreakStmt*>(s.get())) return true;
        if (auto i = dynamic_cast<IfStmt*>(s.get())) {
            if (containsBreak(i->then_branch) || containsBreak(i->else_branch)) return true;
            for (auto& e : i->elif_branches) if (containsBreak(e.second)) return true;
        }
        else if (auto u = dynamic_cast<UnsafeBlock*>(s.get())) { if (containsBreak(u->body)) return true; }
        else if (auto wi = dynamic_cast<WithStmt*>(s.get())) { if (containsBreak(wi->body)) return true; }   /* fix.py3:cb-with */
        else if (auto lf = dynamic_cast<ForStmt*>(s.get())) { if (containsBreak(lf->else_body)) return true; }   /* fix.py3:cb-else */
        else if (auto lw = dynamic_cast<WhileStmt*>(s.get())) { if (containsBreak(lw->else_body)) return true; }
        else if (auto b = dynamic_cast<Block*>(s.get())) { if (containsBreak(b->statements)) return true; }
        else if (auto m = dynamic_cast<MatchStmt*>(s.get())) {
            for (auto& c : m->cases) if (containsBreak(c.body)) return true;
        }
    }
    return false;
}

void CodeGenerator::visit(MatchStmt& node) {
    bool use_switch = true;
    // case Direction.UP: ... is a switch label as well (an enum class converts nowhere, so no ambiguity)
    auto isEnumPattern = [&](Expr* e) {
        auto m = dynamic_cast<MemberAccess*>(e);
        auto id = m ? dynamic_cast<Identifier*>(m->object.get()) : nullptr;
        return id && pycpp::isEnum(id->name) && !lookupVar(id->name) && !pycpp::enumHasAliases(id->name);
    };
    std::set<std::string> seen_patterns;   // a repeated label is not valid in a switch
    for (auto& c : node.cases) {
        if (containsBreak(c.body)) use_switch = false;
        for (auto& p : c.patterns) {
            if (!isIntPattern(p.get()) && !isEnumPattern(p.get())) use_switch = false;
            else if (!seen_patterns.insert(exprToString(p.get())).second) use_switch = false;
        }
    }

    auto emitBody = [&](const std::vector<std::unique_ptr<Stmt>>& body) {
        indent(); pushScope();
        for (auto& s : body) generateStatement(s.get());
        popScope(); dedent();
    };

    if (use_switch) {
        output << getIndent() << "switch (";
        generateExpression(node.subject.get());
        output << ") {\n";
        for (auto& c : node.cases) {
            if (c.is_default) {
                output << getIndent() << "default: {\n";
            }
            else {
                for (size_t i = 0; i < c.patterns.size(); ++i) {
                    output << getIndent() << "case ";
                    generateExpression(c.patterns[i].get());
                    output << (i + 1 < c.patterns.size() ? ":\n" : ": {\n");
                }
            }
            emitBody(c.body);
            const bool jumps = !c.body.empty() &&
                (dynamic_cast<ReturnStmt*>(c.body.back().get()) || dynamic_cast<ContinueStmt*>(c.body.back().get()));
            if (!jumps) { indent(); output << getIndent() << "break;\n"; dedent(); }
            output << getIndent() << "}\n";
        }
        output << getIndent() << "}\n";
        return;
    }

    // if-chain: the subject is evaluated once
    const std::string tmp = "pycpp_match_" + std::to_string(++match_counter);
    output << getIndent() << "{\n";
    indent();
    output << getIndent() << "const auto& " << tmp << " = ";
    generateExpression(node.subject.get());
    output << ";\n";
    bool first = true;
    const MatchCase* fallback = nullptr;
    for (auto& c : node.cases) {
        if (c.is_default) { fallback = &c; continue; }
        output << getIndent() << (first ? "if (" : "else if (");
        for (size_t i = 0; i < c.patterns.size(); ++i) {
            if (i > 0) output << " || ";
            output << tmp << " == ";
            generateExpression(c.patterns[i].get());
        }
        output << ") {\n";
        emitBody(c.body);
        output << getIndent() << "}\n";
        first = false;
    }
    if (fallback) {
        output << getIndent() << (first ? "{\n" : "else {\n");
        emitBody(fallback->body);
        output << getIndent() << "}\n";
    }
    dedent();
    output << getIndent() << "}\n";
}

// ===== New expression kinds =====


std::string CodeGenerator::intLiteralText(long long value) {
    if (value == LLONG_MIN) return "(-9223372036854775807LL - 1)";
    if (value > INT_MAX || value < INT_MIN) return std::to_string(value) + "LL";
    return std::to_string(value);
}

bool CodeGenerator::isSuperCall(Expr* expr) {
    auto call = dynamic_cast<CallExpr*>(expr);
    if (!call || call->is_subscript || !call->arguments.empty()) return false;
    auto id = dynamic_cast<Identifier*>(call->callee.get());
    return id && id->name == "super" && !lookupVar("super");
}

// The object is known to be a class instance (or a pointer), so `obj.pop()` is its own
// method rather than Python's list.pop.
bool CodeGenerator::isUserObject(Expr* expr) {
    if (auto id = dynamic_cast<Identifier*>(expr); id && (id->name == "self" || id->name == "this") && current_class)
        return true;
    if (isModuleExpr(expr)) return true;
    TypeInfo info = exprTypeInfo(expr);
    if (!info.known) return false;
    if (info.ptr > 0) return true;
    if (info.cls.empty() || info.cls == "auto" || info.cls == "str" || info.cls == "std::string") return false;
    return info.cls.rfind("std::", 0) != 0;
}

// [elem for v in it if c ...]  ->  an immediately-invoked lambda that fills a container.
// The element type is taken from the element expression itself: a never-called "probe"
// lambda returns it from inside the same loops, and decltype() of a call to the probe
// gives its type. This works for any element type, including ones from C++ headers.
void CodeGenerator::generateComprehension(Comprehension* comp) {
    useRuntime();   // <cstdlib> for std::abort, <type_traits>
    const std::string capture = lambdaCapture();

    pushScope();
    std::vector<std::string> loop_heads;
    for (auto& clause : comp->clauses) {
        Expr* iterable = clause.iterable.get();
        // for k, v in d.items(): iterate the map itself (its items are key/value pairs)
        if (clause.var_names.size() > 1) {
            if (auto call = dynamic_cast<CallExpr*>(iterable))
                if (auto member = dynamic_cast<MemberAccess*>(call->callee.get()))
                    if (member->member == "items" && call->arguments.empty() && !isUserObject(member->object.get()))
                        iterable = member->object.get();
        }
        Type* elem_type = nullptr;
        if (clause.var_names.size() == 1) {
            TypeInfo info = exprTypeInfo(iterable);
            if (info.known && info.elem) elem_type = info.elem;
        }
        std::string head = "for (auto&& ";
        if (clause.over_dict_keys)   // [k for k in d]: the keys of d
            head += "[" + clause.var_names[0] + ", pycpp_dict_value" + std::to_string(loop_heads.size()) + "]";
        else if (clause.var_names.size() == 1) head += clause.var_names[0];
        else {
            head += "[";
            for (size_t i = 0; i < clause.var_names.size(); ++i) head += (i ? ", " : "") + clause.var_names[i];
            head += "]";
        }
        head += " : " + iterableToString(iterable) + ")";
        loop_heads.push_back(head);
        for (const auto& v : clause.var_names) declareVar(v, elem_type);
    }

    const std::string element = exprToString(comp->element.get());
    const std::string value = comp->value ? exprToString(comp->value.get()) : "";
    std::vector<std::string> conditions;
    for (auto& clause : comp->clauses) {
        std::string c;
        for (auto& cond : clause.conditions) c += (c.empty() ? "" : " && ") + std::string("(") + exprToString(cond.get()) + ")";
        conditions.push_back(c);
    }
    popScope();

    std::string probe_loops, fill_loops, closing;
    for (size_t i = 0; i < loop_heads.size(); ++i) {
        probe_loops += loop_heads[i] + " { ";
        fill_loops += loop_heads[i] + " { ";
        if (!conditions[i].empty()) { fill_loops += "if (" + conditions[i] + ") { "; closing += "} "; }
        closing += "} ";
    }
    std::string probe_closing;
    for (size_t i = 0; i < loop_heads.size(); ++i) probe_closing += "} ";

    output << capture << "() { ";
    // The analyzer's element type, when it knows one, so the container has exactly the
    // type a declaration of it expects; otherwise the probe's.
    auto known = [](const std::string& t) { return !t.empty() && t.find("auto") == std::string::npos; };
    if (comp->kind == Comprehension::Kind::Dict) {
        if (known(comp->element_type) && known(comp->value_type)) {
            output << "pycpp::dict<" << cppTypeText(comp->element_type) << ", " << cppTypeText(comp->value_type)
                   << "> pycpp_r; ";
        }
        else {
            output << "auto pycpp_probe = " << capture << "() { " << probe_loops
                   << "return std::make_pair(" << element << ", " << value << "); " << probe_closing << "std::abort(); }; "
                   << "using pycpp_kv = decltype(pycpp_probe()); "
                   << "pycpp::dict<typename pycpp_kv::first_type, typename pycpp_kv::second_type> pycpp_r; ";
        }
        output << fill_loops << "pycpp_r.insert_or_assign(" << element << ", " << value << "); " << closing;
    }
    else {
        const char* container = comp->kind == Comprehension::Kind::Set ? "std::set" : "std::vector";
        const char* add = comp->kind == Comprehension::Kind::Set ? "insert" : "push_back";
        if (known(comp->element_type)) {
            output << container << "<" << cppTypeText(comp->element_type) << "> pycpp_r; ";
        }
        else {
            output << "auto pycpp_probe = " << capture << "() { " << probe_loops
                   << "return " << element << "; " << probe_closing << "std::abort(); }; "
                   << container << "<std::decay_t<decltype(pycpp_probe())>> pycpp_r; ";
        }
        output << fill_loops << "pycpp_r." << add << "(" << element << "); " << closing;
    }
    output << "return pycpp_r; }()";
}

// f"a {x:.2f} b"  ->  (std::string("a ") + pycpp::format_spec(x, ".2f") + " b")
void CodeGenerator::generateFString(FString* fs) {
    require("string");
    output << "(std::string()";
    for (auto& part : fs->parts) {
        output << " + ";
        if (!part.expr) {
            output << "std::string(\"" << cppEscape(part.text) << "\")";
            continue;
        }
        useRuntime();
        if (!part.debug_text.empty()) output << "std::string(\"" << cppEscape(part.debug_text) << "\") + ";
        const std::string value = exprToString(part.expr.get());
        std::string text = part.conversion == 'r' ? "pycpp::to_repr(" + value + ")" : value;
        if (part.spec_expr) output << "pycpp::format_spec(" << text << ", " << exprToString(part.spec_expr.get()) << ")";
        else if (!part.spec.empty()) output << "pycpp::format_spec(" << text << ", \"" << cppEscape(part.spec) << "\")";
        else if (part.conversion == 'r') output << text;
        else output << "pycpp::to_str(" << value << ")";
    }
    output << ")";
}

// lambda a, b: a + b  ->  [&](auto&& a, auto&& b) { return (a + b); }
// Parameters bind to the arguments without copying them (a Python lambda cannot rebind its
// parameters, so nothing observes the difference): sort(key=lambda e: e.hp) over a list of
// box[Enemy] or of large objects copies nothing.
// A lambda that is returned or stored in a member outlives the variables around it, so
// it captures by copy instead.
void CodeGenerator::generateLambda(Lambda* lambda) {
    std::string capture = "[&]";
    if (!current_function) capture = "[]";
    else if (lambda->by_value) capture = current_class ? "[=, this]" : "[=]";
    output << capture << "(";
    pushScope();
    const std::set<std::string> saved_params = lambda_params;
    for (size_t i = 0; i < lambda->params.size(); ++i) {
        output << (i ? ", " : "") << "auto&& " << lambda->params[i];
        declareVar(lambda->params[i], nullptr);
        lambda_params.insert(lambda->params[i]);
    }
    output << ") { return ";
    generateExpression(lambda->body.get());
    output << "; }";
    lambda_params = saved_params;
    popScope();
}

// with a as x, b as y: body
//   { auto&& t1 = a; auto x = t1.__enter__(); Defer d1(t1.__exit__()); ...; body }
// Items exit in reverse order, however the block is left (return, break, exception).
void CodeGenerator::visit(WithStmt& node) {   /* fix.py3:with-cg */
    useRuntime();
    output << getIndent() << "{\n";
    indent();
    pushScope();
    for (auto& item : node.items) {
        const std::string temp = "pycpp_with_" + std::to_string(++defer_counter);
        const char* arrow = item.through_pointer ? "->" : ".";
        output << getIndent() << "auto&& " << temp << " = ";
        generateExpression(item.value.get());
        output << ";\n";
        if (item.enter_returns && !item.alias.empty()) {
            output << getIndent() << "auto " << item.alias << " = " << temp << arrow << "__enter__();\n";
        }
        else {
            output << getIndent() << temp << arrow << "__enter__();\n";
            if (!item.alias.empty()) {   // __enter__ returns nothing: the alias is the object itself
                if (item.through_pointer) output << getIndent() << "auto " << item.alias << " = " << temp << ";\n";
                else output << getIndent() << "auto& " << item.alias << " = " << temp << ";\n";
            }
        }
        if (!item.alias.empty()) declareVar(item.alias, item.alias_decl.get());
        output << getIndent() << "pycpp::Defer pycpp_defer_" << ++defer_counter << "([&]() { "
               << temp << arrow << "__exit__(); });\n";
    }
    for (auto& stmt : node.body) generateStatement(stmt.get());
    popScope();
    dedent();
    output << getIndent() << "}\n";
}

void CodeGenerator::visit(TupleLiteral& node) {
    generateExpression(&node);
}

// a, b = value: the value is evaluated once into a temporary, then every target is
// assigned from it (or declared, when it is a new name). `a, b = b, a` therefore swaps.
void CodeGenerator::visit(UnpackStmt& node) {
    const std::string tmp = "pycpp_unpack_" + std::to_string(++unpack_counter);
    output << getIndent() << "auto " << tmp << " = ";
    if (node.from_list) generateIterable(node.value.get());   // [1, 2] must be a vector, not a braced list
    else generateExpression(node.value.get());
    output << ";\n";
    if (node.from_list) {   // a, b = xs: exactly as many values as names
        useRuntime();
        output << getIndent() << "pycpp::check_unpack(" << tmp << ".size(), " << node.targets.size() << ");\n";
    }
    for (size_t i = 0; i < node.targets.size(); ++i) {
        const std::string element = node.from_list ? tmp + "[" + std::to_string(i) + "]"
                                                   : "std::get<" + std::to_string(i) + ">(" + tmp + ")";
        auto id = dynamic_cast<Identifier*>(node.targets[i].get());
        if (id && i < node.is_new.size() && node.is_new[i]) {
            std::string type = i < node.new_types.size() ? node.new_types[i] : std::string();
            auto mentions = [&type](const char* word) { return type.find(word) != std::string::npos; };
            if (type.empty() || mentions("auto") || mentions("unknown") || mentions("None") || mentions("void"))
                type = "auto";
            output << getIndent() << cppTypeText(type) << " " << id->name << " = " << element << ";\n";
            declareVar(id->name, nullptr);
            continue;
        }
        if (auto sub = dynamic_cast<CallExpr*>(node.targets[i].get()); sub && sub->is_subscript)
            subscript_write = true;   // d[k], x = ... inserts into a dict
        output << getIndent();
        generateExpression(node.targets[i].get());
        output << " = " << element << ";\n";
    }
}
