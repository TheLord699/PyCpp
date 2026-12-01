// Ownership and lifetime checks, run on every function after the analyzer has typed it.
//
// Always on (each report is certain, not a guess):
//   E0116  a variable is used after move(x) handed its value away
//   E0118  a pointer is used after mem.free(p)
//   E0119  the same pointer is freed twice
//   E0120  a pointer or reference to a local outlives it (returned, or stored in self / a global)
//   E0121  a list, dict or set is resized while a for loop goes through it
//   W0011  memory from mem.alloc is never freed, returned or handed over
//
// With --borrow-check (or `# pycpp: borrow-check` in the file), additionally:
//   E0122  one variable is passed to two reference parameters of a call (checked in the analyzer)
//   E0123  a borrowed pointer (a *T parameter, &x) is stored where it can outlive its owner
//   E0125  a leak is an error, and passing a pointer to a function does not hand it over
//   E0120  a pointer into a list (p = &xs[i]) is used after the list was resized
//
// The flow-sensitive checks (moves, frees, resized lists) follow every path through the
// function: a value is only reported when it is moved/freed on *all* paths that reach the use,
// so branches never produce false alarms. Loops are walked twice, which finds a value moved at
// the end of one iteration and used again in the next.

#include "../include/semantic_analyzer.h"
#include "../include/diagnostics.h"
#include <functional>
#include <map>
#include <set>

bool& SemanticAnalyzer::borrowCheck() { static bool on = false; return on; }

namespace {
bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

// "xs", "self.items", "a.b.c" for a chain of names; "" for anything else
std::string pathOf(Expr* e) {
    if (auto id = dynamic_cast<Identifier*>(e)) return id->name;
    if (auto m = dynamic_cast<MemberAccess*>(e)) {
        const std::string base = pathOf(m->object.get());
        return base.empty() ? "" : base + "." + m->member;
    }
    return "";
}

// The variable a place starts from: x in x, x.a.b, x[i].c, &x
Identifier* rootOf(Expr* e) {
    for (int guard = 0; e && guard < 256; ++guard) {
        if (auto id = dynamic_cast<Identifier*>(e)) return id;
        if (auto m = dynamic_cast<MemberAccess*>(e)) { e = m->object.get(); continue; }
        if (auto c = dynamic_cast<CallExpr*>(e); c && c->is_subscript) { e = c->callee.get(); continue; }
        if (auto u = dynamic_cast<UnaryOp*>(e); u && (u->op == "&" || u->op == "*")) { e = u->operand.get(); continue; }
        return nullptr;
    }
    return nullptr;
}

bool isCallTo(Expr* e, const char* name) {
    auto c = dynamic_cast<CallExpr*>(e);
    if (!c || c->is_subscript) return false;
    auto id = dynamic_cast<Identifier*>(c->callee.get());
    return id && id->name == name;
}

bool isMemCall(Expr* e, const char* member) {
    auto c = dynamic_cast<CallExpr*>(e);
    if (!c || c->is_subscript) return false;
    auto m = dynamic_cast<MemberAccess*>(c->callee.get());
    auto id = m ? dynamic_cast<Identifier*>(m->object.get()) : nullptr;
    return id && id->name == "mem" && m->member == member;
}

bool isNone(Expr* e) { return dynamic_cast<NoneLiteral*>(e) != nullptr; }

// List/dict/set methods that change the number of elements
bool resizes(const std::string& method) {
    static const std::set<std::string> names = { "append", "extend", "insert", "remove", "pop", "clear", "add",
                                                 "discard", "update", "popitem", "setdefault" };
    return names.count(method) > 0;
}
}   // namespace

struct LifetimeChecker {
    SemanticAnalyzer& A;
    FunctionDef* fn;
    const bool strict;

    // ---- what the function declares ----
    std::map<std::string, std::string> local_types;   // locals and parameters -> C++ type ("" when unknown)
    std::map<std::string, char> param_passing;         // parameter -> 'v' / 'r' / 'c' / 'p'
    std::set<std::string> loop_vars;                    // for-loop targets (may refer into a container)

    // ---- flow state ----
    enum class St { Moved, Freed, Invalid, Maybe };    // absent from the map: usable
    struct Var { St st; int line = 0; std::string what; bool previous_iteration = false; };
    using State = std::map<std::string, Var>;
    struct Flow { State st; bool live = true; };
    std::vector<std::vector<State>> breaks, continues;
    std::map<std::string, std::string> points_into;    // strict: p = &xs[i] -> p points into "xs"
    std::set<std::pair<int, int>> reported;

    LifetimeChecker(SemanticAnalyzer& a, FunctionDef* f) : A(a), fn(f), strict(SemanticAnalyzer::borrowCheck()) {}

    // ---------------------------------------------------------------- reporting
    void report(bool is_error, const char* code, const std::string& message, const ASTNode* node,
                const std::string& note, const std::string& hint) {
        const SourceSpan s = spanOf(node);
        if (!reported.insert({ s.line, s.column }).second) return;
        pycpp::Diagnostic d;
        d.severity = is_error ? pycpp::Severity::Error : pycpp::Severity::Warning;
        d.code = code;
        d.message = message;
        d.line = s.line;
        d.column = s.column;
        d.length = s.length;
        d.hint = hint;
        if (!note.empty()) d.notes.push_back(note);
        if (is_error) throw pycpp::CompileError(d);
        pycpp::emit(d);
    }

    // ---------------------------------------------------------------- declarations
    void collectLocals(const std::vector<std::unique_ptr<Stmt>>& body) {
        for (auto& st : body) collectLocals(st.get());
    }
    void collectLocals(Stmt* s) {
        if (!s) return;
        if (auto v = dynamic_cast<VarDecl*>(s)) {
            if (v->var_name.find('.') == std::string::npos && !local_types.count(v->var_name))
                local_types[v->var_name] = v->type ? A.typeToString(v->type.get()) : "";
        }
        else if (auto i = dynamic_cast<IfStmt*>(s)) {
            collectLocals(i->then_branch);
            for (auto& e : i->elif_branches) collectLocals(e.second);
            collectLocals(i->else_branch);
        }
        else if (auto w = dynamic_cast<WhileStmt*>(s)) { collectLocals(w->body); collectLocals(w->else_body); }
        else if (auto f = dynamic_cast<ForStmt*>(s)) {
            loop_vars.insert(f->var_name);
            for (auto& n : f->var_names) loop_vars.insert(n);
            collectLocals(f->body);
            collectLocals(f->else_body);
        }
        else if (auto b = dynamic_cast<Block*>(s)) collectLocals(b->statements);
        else if (auto u = dynamic_cast<UnsafeBlock*>(s)) collectLocals(u->body);
        else if (auto t = dynamic_cast<TryStmt*>(s)) {
            collectLocals(t->body);
            for (auto& h : t->handlers) collectLocals(h.body);
            collectLocals(t->else_body);
            collectLocals(t->finally_body);
        }
        else if (auto m = dynamic_cast<MatchStmt*>(s)) { for (auto& c : m->cases) collectLocals(c.body); }
        else if (auto w2 = dynamic_cast<WithStmt*>(s)) {
            for (auto& item : w2->items) if (!item.alias.empty()) loop_vars.insert(item.alias);   // may be a reference
            collectLocals(w2->body);
        }
        else if (auto un = dynamic_cast<UnpackStmt*>(s)) {
            for (size_t k = 0; k < un->targets.size(); ++k)
                if (auto id = dynamic_cast<Identifier*>(un->targets[k].get()); id && !local_types.count(id->name))
                    local_types[id->name] = k < un->new_types.size() ? un->new_types[k] : "";
        }
    }

    bool isLocal(const std::string& name) const { return local_types.count(name) > 0 && name != "self"; }
    bool isGlobal(const std::string& name) {
        if (isLocal(name) || loop_vars.count(name) || name == "self") return false;
        auto s = A.findSymbol(name);
        return s && s->scope_level == 0 && s->type != "function" && s->type != "class" && s->type != "imported_symbol";
    }

    // C++ type of a place (x, x.a, x[i].b), "" when unknown
    std::string typeOfPlace(Expr* e) {
        if (auto id = dynamic_cast<Identifier*>(e)) {
            if (auto it = local_types.find(id->name); it != local_types.end()) return it->second;
            if (id->name == "self" && A.current_class) return A.current_class->name + "*";
            return "";
        }
        if (auto m = dynamic_cast<MemberAccess*>(e)) {
            const std::string object = typeOfPlace(m->object.get());
            if (object.empty()) return "";
            const auto* attr = A.findAttribute(A.objectTypeForMember(object), m->member);
            return attr ? attr->type : "";
        }
        if (auto c = dynamic_cast<CallExpr*>(e); c && c->is_subscript) {
            const std::string container = typeOfPlace(c->callee.get());
            if (starts(container, "std::vector<")) return A.elementTypeOf(container);
            if (starts(container, "std::map<")) {
                const auto parts = splitTopLevel(container.substr(9, container.size() - 10));
                return parts.size() == 2 ? parts[1] : "";
            }
            return "";
        }
        return "";
    }
    static std::vector<std::string> splitTopLevel(const std::string& s) {
        std::vector<std::string> out;
        int depth = 0;
        std::string cur;
        for (char ch : s) {
            if (ch == '<') depth++;
            if (ch == '>') depth--;
            if (ch == ',' && depth == 0) { out.push_back(cur); cur.clear(); continue; }
            if (!(ch == ' ' && cur.empty())) cur += ch;
        }
        if (!cur.empty()) out.push_back(cur);
        return out;
    }
    static bool reachesHeap(const std::string& type) {   // a pointer or smart pointer: what it refers to lives elsewhere
        return (!type.empty() && type.back() == '*') || starts(type, "std::unique_ptr<") || starts(type, "std::shared_ptr<");
    }

    // The storage of this place belongs to the function (a local or a by-value parameter, or part
    // of one), so it is destroyed when the function returns.
    bool storageIsLocal(Expr* e) {
        if (auto id = dynamic_cast<Identifier*>(e)) {
            if (!isLocal(id->name) || loop_vars.count(id->name)) return false;
            auto p = param_passing.find(id->name);
            return p == param_passing.end() || p->second == 'v' || p->second == 'p';
        }
        if (auto m = dynamic_cast<MemberAccess*>(e)) {
            const std::string object = typeOfPlace(m->object.get());
            if (object.empty() || reachesHeap(object)) return false;
            return storageIsLocal(m->object.get());
        }
        if (auto c = dynamic_cast<CallExpr*>(e); c && c->is_subscript) {
            const std::string container = typeOfPlace(c->callee.get());
            if (!starts(container, "std::vector<") && !starts(container, "std::map<")) return false;
            return storageIsLocal(c->callee.get());   // the elements die with their (local) container
        }
        return false;
    }

    // A value that points at local storage: &local..., or the object owned by a local box
    // (lent to a *T with pycpp::borrow). Returns the local's name, or "".
    std::string pointsToLocal(Expr* value) {
        if (auto u = dynamic_cast<UnaryOp*>(value); u && u->op == "&" && storageIsLocal(u->operand.get())) {
            Identifier* root = rootOf(u->operand.get());
            return root ? root->name : "";
        }
        if (auto c = dynamic_cast<CallExpr*>(value); c && isCallTo(c, "pycpp::borrow") && c->arguments.size() == 1)
            if (auto id = dynamic_cast<Identifier*>(c->arguments[0].get());
                id && isLocal(id->name) && !loop_vars.count(id->name) && starts(local_types[id->name], "std::unique_ptr<")) {
                auto p = param_passing.find(id->name);
                if (p == param_passing.end() || p->second == 'v') return id->name;
            }
        return "";
    }

    // ---------------------------------------------------------------- flow state helpers
    static State merge(const State& a, const State& b) {
        State out;
        for (const auto& [name, va] : a) {
            auto it = b.find(name);
            if (it == b.end()) out[name] = { St::Maybe, va.line, va.what };
            else if (it->second.st == va.st) out[name] = va;
            else out[name] = { St::Maybe, va.line, va.what };
        }
        for (const auto& [name, vb] : b)
            if (!a.count(name)) out[name] = { St::Maybe, vb.line, vb.what };
        return out;
    }
    static Flow mergeFlows(const std::vector<Flow>& flows) {
        Flow out;
        out.live = false;
        for (const auto& f : flows) {
            if (!f.live) continue;
            if (!out.live) { out.st = f.st; out.live = true; }
            else out.st = merge(out.st, f.st);
        }
        return out;
    }
    static Flow mergeStates(const std::vector<State>& states) {
        std::vector<Flow> flows;
        for (const auto& s : states) flows.push_back({ s, true });
        return mergeFlows(flows);
    }

    std::string when(const Var& v) const {
        std::string text = "line " + std::to_string(v.line);
        if (v.previous_iteration) text += ", in the previous iteration of the loop";
        return text;
    }

    void use(Identifier* id, State& s) {
        auto it = s.find(id->name);
        if (it == s.end()) return;
        const Var& v = it->second;
        if (v.st == St::Moved)
            report(true, "E0116", "'" + id->name + "' is used after its value was moved away", id,
                   "moved by move(" + id->name + ") at " + when(v),
                   "give '" + id->name + "' a new value before this use, or move a copy instead of the original");
        else if (v.st == St::Freed)
            report(true, "E0118", "'" + id->name + "' is used after mem.free", id,
                   "freed at " + when(v), "use the object before freeing it, or give '" + id->name + "' a new value first");
        else if (v.st == St::Invalid)
            report(true, "E0120", "'" + id->name + "' points into '" + v.what + "', which was resized since", id,
                   "'" + v.what + "' changed size at " + when(v) + "; its elements may have moved in memory",
                   "take the pointer again after changing the list, or keep an index instead of a pointer");
    }

    void invalidatePointersInto(const std::string& container, int line, State& s) {
        if (!strict) return;
        for (const auto& [ptr, target] : points_into)
            if (target == container) s[ptr] = { St::Invalid, line, container };
    }

    // ---------------------------------------------------------------- expressions
    void eval(Expr* e, State& s) {
        if (!e) return;
        if (auto id = dynamic_cast<Identifier*>(e)) { use(id, s); return; }
        if (auto c = dynamic_cast<CallExpr*>(e)) { evalCall(c, s); return; }
        if (auto b = dynamic_cast<BinaryOp*>(e)) { evalBinary(b, s); return; }
        if (auto u = dynamic_cast<UnaryOp*>(e)) { eval(u->operand.get(), s); return; }
        if (auto t = dynamic_cast<TernaryOp*>(e)) {
            eval(t->condition.get(), s);
            State other = s;
            eval(t->then_expr.get(), s);
            eval(t->else_expr.get(), other);
            s = merge(s, other);
            return;
        }
        if (dynamic_cast<Lambda*>(e)) return;   // runs later: its uses are not ordered with this code
        if (auto comp = dynamic_cast<Comprehension*>(e)) {
            State inner = s;
            for (auto& clause : comp->clauses) {
                eval(clause.iterable.get(), inner);
                for (auto& n : clause.var_names) inner.erase(n);   // its own loop variables
                for (auto& cond : clause.conditions) eval(cond.get(), inner);
            }
            eval(comp->element.get(), inner);
            eval(comp->value.get(), inner);
            return;
        }
        if (auto m = dynamic_cast<MemberAccess*>(e)) { eval(m->object.get(), s); return; }
        if (auto l = dynamic_cast<ListLiteral*>(e)) { for (auto& x : l->elements) eval(x.get(), s); return; }
        if (auto tu = dynamic_cast<TupleLiteral*>(e)) { for (auto& x : tu->elements) eval(x.get(), s); return; }
        if (auto d = dynamic_cast<DictLiteral*>(e)) {
            for (auto& kv : d->items) { eval(kv.first.get(), s); eval(kv.second.get(), s); }
            return;
        }
        if (auto sl = dynamic_cast<SliceExpr*>(e)) {
            eval(sl->start.get(), s); eval(sl->stop.get(), s); eval(sl->step.get(), s);
            return;
        }
        if (auto cc = dynamic_cast<ChainedComparison*>(e)) { for (auto& x : cc->operands) eval(x.get(), s); return; }
        if (auto fs = dynamic_cast<FString*>(e)) { for (auto& part : fs->parts) eval(part.expr.get(), s); return; }
    }

    void evalCall(CallExpr* c, State& s) {
        // move(x): x is used, then holds nothing until it is given a new value
        if (isCallTo(c, "move") && c->arguments.size() == 1 && A.isBuiltinNamed("move")) {
            if (auto id = dynamic_cast<Identifier*>(c->arguments[0].get()); id && id->name != "self") {
                use(id, s);
                s[id->name] = { St::Moved, c->line, "" };
                points_into.erase(id->name);
                return;
            }
        }
        // mem.free(p): p is used, then points at freed memory
        if (isMemCall(c, "free") && c->arguments.size() == 1) {
            if (auto id = dynamic_cast<Identifier*>(c->arguments[0].get())) {
                auto it = s.find(id->name);
                if (it != s.end() && it->second.st == St::Freed)
                    report(true, "E0119", "'" + id->name + "' is freed twice", c,
                           "it was already freed at " + when(it->second),
                           "free each object once; set the pointer to None after freeing it if it may be freed again");
                use(id, s);
                s[id->name] = { St::Freed, c->line, "" };
                return;
            }
        }
        eval(c->callee.get(), s);
        for (auto& a : c->arguments) eval(a.get(), s);
        // xs.append(...) and friends: pointers into xs (strict) may now dangle
        if (auto m = dynamic_cast<MemberAccess*>(c->callee.get()); m && !c->is_subscript && resizes(m->member)) {
            const std::string target = pathOf(m->object.get());
            if (!target.empty()) invalidatePointersInto(target, c->line, s);
        }
    }

    void evalBinary(BinaryOp* b, State& s) {
        const std::string& op = b->op;
        if (op == "=") {
            eval(b->right.get(), s);
            assign(b->left.get(), b->right.get(), s);
            return;
        }
        static const std::set<std::string> compound = { "+=", "-=", "*=", "/=", "//=", "%=", "**=", "&=", "|=",
                                                         "^=", "<<=", ">>=" };
        if (compound.count(op)) {
            eval(b->left.get(), s);   // x += 1 reads x
            eval(b->right.get(), s);
            if (dynamic_cast<Identifier*>(b->left.get())) {
                const std::string target = pathOf(b->left.get());
                if (op == "+=" || op == "*=") invalidatePointersInto(target, b->line, s);   // xs += ys
            }
            return;
        }
        if (op == "and" || op == "or") {   // the right side only runs sometimes
            eval(b->left.get(), s);
            State other = s;
            eval(b->right.get(), other);
            s = merge(s, other);
            return;
        }
        // `x is None` after move(x) / mem.free(x) only looks at the (emptied) pointer itself
        if ((op == "is" || op == "is not" || op == "==" || op == "!=") &&
            ((isNone(b->right.get()) && dynamic_cast<Identifier*>(b->left.get())) ||
             (isNone(b->left.get()) && dynamic_cast<Identifier*>(b->right.get()))))
            return;
        eval(b->left.get(), s);
        eval(b->right.get(), s);
    }

    void assign(Expr* target, Expr* value, State& s) {
        if (auto id = dynamic_cast<Identifier*>(target)) {
            s.erase(id->name);   // a new value: usable again
            points_into.erase(id->name);
            if (strict && value) {
                if (auto u = dynamic_cast<UnaryOp*>(value); u && u->op == "&") {   // p = &xs[i] / &xs[i].x
                    Expr* place = u->operand.get();
                    while (auto m = dynamic_cast<MemberAccess*>(place)) place = m->object.get();
                    if (auto sub = dynamic_cast<CallExpr*>(place); sub && sub->is_subscript) {
                        const std::string container = pathOf(sub->callee.get());
                        if (!container.empty() && starts(typeOfPlace(sub->callee.get()), "std::vector<"))
                            points_into[id->name] = container;
                    }
                }
            }
            return;
        }
        // x.a = ..., x[i] = ...: the object/container is used
        if (auto m = dynamic_cast<MemberAccess*>(target)) { eval(m->object.get(), s); return; }
        if (auto c = dynamic_cast<CallExpr*>(target)) {
            eval(c->callee.get(), s);
            for (auto& a : c->arguments) eval(a.get(), s);
            return;
        }
        eval(target, s);
    }

    // ---------------------------------------------------------------- statements
    Flow run(const std::vector<std::unique_ptr<Stmt>>& body, Flow in) {
        for (auto& st : body) {
            if (!in.live) break;   // unreachable (reported elsewhere)
            in = step(st.get(), std::move(in));
        }
        return in;
    }

    Flow step(Stmt* st, Flow in) {
        State& s = in.st;
        if (auto es = dynamic_cast<ExprStmt*>(st)) { eval(es->expr.get(), s); return in; }
        if (auto v = dynamic_cast<VarDecl*>(st)) {
            eval(v->value.get(), s);
            if (v->var_name.find('.') == std::string::npos) {
                Identifier tmp;
                tmp.name = v->var_name;
                assign(&tmp, v->value.get(), s);
            }
            return in;
        }
        if (auto un = dynamic_cast<UnpackStmt*>(st)) {
            eval(un->value.get(), s);
            for (auto& t : un->targets) assign(t.get(), nullptr, s);
            return in;
        }
        if (auto r = dynamic_cast<ReturnStmt*>(st)) { eval(r->value.get(), s); in.live = false; return in; }
        if (auto ra = dynamic_cast<RaiseStmt*>(st)) { eval(ra->value.get(), s); in.live = false; return in; }
        if (dynamic_cast<BreakStmt*>(st)) {
            if (!breaks.empty()) breaks.back().push_back(s);
            in.live = false;
            return in;
        }
        if (dynamic_cast<ContinueStmt*>(st)) {
            if (!continues.empty()) continues.back().push_back(s);
            in.live = false;
            return in;
        }
        if (auto i = dynamic_cast<IfStmt*>(st)) {
            std::vector<Flow> outs;
            State cond = s;
            eval(i->condition.get(), cond);
            outs.push_back(run(i->then_branch, { cond, true }));
            for (auto& el : i->elif_branches) {
                eval(el.first.get(), cond);
                outs.push_back(run(el.second, { cond, true }));
            }
            outs.push_back(run(i->else_branch, { cond, true }));
            return mergeFlows(outs);
        }
        if (auto w = dynamic_cast<WhileStmt*>(st)) {
            auto lit = dynamic_cast<BoolLiteral*>(w->condition.get());
            const bool forever = lit && lit->value;
            return loop(in, w->condition.get(), {}, w->body, w->else_body, forever);
        }
        if (auto f = dynamic_cast<ForStmt*>(st)) {
            eval(f->iterable.get(), s);
            std::vector<std::string> vars = f->var_names;
            if (vars.empty()) vars.push_back(f->var_name);
            return loop(in, nullptr, vars, f->body, f->else_body, false);
        }
        if (auto b = dynamic_cast<Block*>(st)) return run(b->statements, in);
        if (auto u = dynamic_cast<UnsafeBlock*>(st)) return run(u->body, in);
        if (auto t = dynamic_cast<TryStmt*>(st)) {
            const State before = s;
            Flow body = run(t->body, in);
            // an exception can come from anywhere in the body: the handlers see either state
            const State at_handler = body.live ? merge(before, body.st) : before;
            std::vector<Flow> outs;
            outs.push_back(run(t->else_body, body));
            for (auto& h : t->handlers) {
                State hs = at_handler;
                if (!h.var_name.empty()) hs.erase(h.var_name);
                outs.push_back(run(h.body, { hs, true }));
            }
            Flow joined = mergeFlows(outs);
            if (t->finally_body.empty()) return joined;
            // finally runs on every way out, also after return/raise
            std::vector<Flow> every = outs;
            for (auto& o : every) o.live = true;
            Flow fin = run(t->finally_body, mergeFlows(every));
            if (!joined.live) fin.live = false;
            else fin.st = merge(fin.st, run(t->finally_body, joined).st);
            return fin;
        }
        if (auto wi = dynamic_cast<WithStmt*>(st)) {
            for (auto& item : wi->items) {
                eval(item.value.get(), s);
                if (!item.alias.empty()) s.erase(item.alias);
            }
            return run(wi->body, in);
        }
        if (auto m = dynamic_cast<MatchStmt*>(st)) {
            eval(m->subject.get(), s);
            std::vector<Flow> outs;
            bool has_default = false;
            for (auto& c : m->cases) {
                has_default = has_default || c.is_default;
                outs.push_back(run(c.body, in));
            }
            if (!has_default) outs.push_back(in);
            return mergeFlows(outs);
        }
        if (auto d = dynamic_cast<DelStmt*>(st)) {
            for (auto& t : d->targets) {
                eval(t.get(), s);
                if (auto sub = dynamic_cast<CallExpr*>(t.get()); sub && sub->is_subscript)
                    invalidatePointersInto(pathOf(sub->callee.get()), d->line, s);
            }
            return in;
        }
        // defer runs at the end of the block; nested def/class bodies are checked on their own
        return in;
    }

    // A loop body runs zero or more times. The second walk starts from the state at the end of
    // the first one: a value moved there is definitely gone when the next iteration uses it.
    Flow loop(Flow in, Expr* condition, const std::vector<std::string>& vars,
              const std::vector<std::unique_ptr<Stmt>>& body, const std::vector<std::unique_ptr<Stmt>>& else_body,
              bool forever) {
        auto iteration = [&](State start, std::vector<State>& brk, std::vector<State>& cont) -> Flow {
            if (condition) eval(condition, start);
            for (auto& v : vars) { start.erase(v); points_into.erase(v); }
            breaks.emplace_back();
            continues.emplace_back();
            Flow end = run(body, { start, true });
            brk = std::move(breaks.back());
            cont = std::move(continues.back());
            breaks.pop_back();
            continues.pop_back();
            return end;
        };
        std::vector<State> brk1, cont1, brk2, cont2;
        const State head0 = in.st;
        Flow end1 = iteration(head0, brk1, cont1);

        std::vector<State> back = cont1;
        if (end1.live) back.push_back(end1.st);
        Flow back_edge = mergeStates(back);
        if (back_edge.live) {
            State second = back_edge.st;
            for (auto& [name, v] : second) {
                auto before = head0.find(name);
                if (before == head0.end() || before->second.st != v.st) v.previous_iteration = true;
            }
            Flow end2 = iteration(second, brk2, cont2);
            if (end2.live) back.push_back(end2.st);
            for (auto& c : cont2) back.push_back(c);
        }
        for (auto& b : brk2) brk1.push_back(b);

        // where the loop condition is false: before the first iteration or after any later one
        std::vector<State> at_head = back;
        at_head.push_back(head0);
        Flow head = mergeStates(at_head);
        if (condition) eval(condition, head.st);

        std::vector<Flow> exits;
        if (!forever) exits.push_back(run(else_body, head));
        for (auto& b : brk1) exits.push_back({ b, true });
        return mergeFlows(exits);
    }

    // ---------------------------------------------------------------- structural checks
    // dangling pointers, collections changed while iterated, leaks, borrowed pointers escaping
    struct Owner { int line = 0, column = 0; const ASTNode* at = nullptr; bool handled = false; };
    std::map<std::string, Owner> owners;   // locals holding memory from mem.alloc
    std::set<std::string> ptr_to_local;    // pointer locals only ever assigned &local
    std::set<std::string> ptr_elsewhere;   // ... assigned something else at least once

    bool storesOutside(Expr* target) {     // the object/variable written outlives this call
        if (auto id = dynamic_cast<Identifier*>(target)) return isGlobal(id->name);
        Identifier* root = rootOf(target);
        if (!root) return false;
        if (root->name == "self") return true;
        if (isGlobal(root->name)) return true;
        auto p = param_passing.find(root->name);
        if (p != param_passing.end()) {
            // a parameter's object belongs to the caller unless it is a by-value copy
            if (p->second != 'v') return true;
            return reachesHeap(local_types[root->name]);
        }
        // a local pointer reaches an object that outlives the call
        if (isLocal(root->name)) {
            Expr* object = target;
            if (auto m = dynamic_cast<MemberAccess*>(target)) object = m->object.get();
            else if (auto c = dynamic_cast<CallExpr*>(target)) object = c->callee.get();
            return reachesHeap(typeOfPlace(object)) || (object != root && !storageIsLocal(object));
        }
        return false;
    }

    std::string borrowedParam(Expr* value) {   // strict: a value borrowed from the caller
        if (auto id = dynamic_cast<Identifier*>(value)) {
            auto p = param_passing.find(id->name);
            if (p != param_passing.end() && p->second == 'p') return id->name;
        }
        if (auto u = dynamic_cast<UnaryOp*>(value); u && u->op == "&") {
            Identifier* root = rootOf(u->operand.get());
            auto p = root ? param_passing.find(root->name) : param_passing.end();
            if (p != param_passing.end() && (p->second == 'r' || p->second == 'c')) return root->name;
        }
        return "";
    }

    void checkStore(Expr* target, Expr* value, const ASTNode* at, const std::string& where) {
        if (!value) return;
        const std::string local = pointsToLocal(value);
        if (local.empty()) {
            if (auto id = dynamic_cast<Identifier*>(value); id && ptr_to_local.count(id->name) && !ptr_elsewhere.count(id->name))
                if (storesOutside(target))
                    report(true, "E0120", "'" + id->name + "' points to a local variable and is stored in " + where +
                           ", which outlives this function", at,
                           "the variable it points to is destroyed when the function returns",
                           "store the value itself, or a box[T] / shared[T]");
        }
        else if (storesOutside(target)) {
            const bool boxed = isCallTo(value, "pycpp::borrow");
            report(true, "E0120", std::string(boxed ? "a pointer to the object owned by the local box '" : "a pointer to the local '") +
                   local + "' is stored in " + where + ", which outlives this function", at,
                   "'" + local + (boxed ? "' frees its object when the function returns; the pointer would dangle"
                                        : "' is destroyed when the function returns; the pointer would dangle"),
                   "store the value itself (a copy), or hand the object over: box[T] with move(), or shared[T]");
        }
        if (strict) {
            const std::string borrowed = borrowedParam(value);
            if (!borrowed.empty() && storesOutside(target))
                report(true, "E0123", "the borrowed pointer '" + borrowed + "' is stored in " + where, at,
                       "'" + borrowed + "' belongs to the caller, who may free it while " + where + " still points to it",
                       "take a shared[T] (or weak[T]) parameter, or a box[T] to take ownership");
        }
    }

    void scan(const std::vector<std::unique_ptr<Stmt>>& body) {
        for (size_t i = 0; i < body.size(); ++i) scanStmt(body[i].get());
    }

    void notePointerAssign(const std::string& name, Expr* value) {
        if (!isLocal(name)) return;
        const std::string t = local_types[name];
        if (t.empty() || t.back() != '*') return;
        if (!pointsToLocal(value).empty()) ptr_to_local.insert(name);
        else ptr_elsewhere.insert(name);
    }

    void scanExprStores(Expr* e) {
        pycpp::forEachExpr(e, [&](Expr* x) {
            if (auto b = dynamic_cast<BinaryOp*>(x); b && b->op == "=") {
                const std::string where = pathOf(b->left.get()).empty() ? "this place" : "'" + pathOf(b->left.get()) + "'";
                checkStore(b->left.get(), b->right.get(), b, where);
                if (auto id = dynamic_cast<Identifier*>(b->left.get())) notePointerAssign(id->name, b->right.get());
            }
            if (auto c = dynamic_cast<CallExpr*>(x); c && !c->is_subscript)
                if (auto m = dynamic_cast<MemberAccess*>(c->callee.get());
                    m && (m->member == "append" || m->member == "insert" || m->member == "add" || m->member == "setdefault") &&
                    !c->arguments.empty())
                    checkStore(m->object.get(), c->arguments.back().get(), c,
                               "'" + (pathOf(m->object.get()).empty() ? std::string("the container") : pathOf(m->object.get())) + "'");
        });
    }

    void scanStmt(Stmt* st) {
        if (!st) return;
        if (auto es = dynamic_cast<ExprStmt*>(st)) {
            scanExprStores(es->expr.get());
            if (isMemCall(es->expr.get(), "alloc"))
                report(false, strict ? "E0125" : "W0011", "the memory from this mem.alloc is never freed", es->expr.get(),
                       "the pointer is not stored anywhere, so nothing can free it",
                       "keep the pointer (p = mem.alloc[T](...)) and free it, or use box[T]");
        }
        else if (auto v = dynamic_cast<VarDecl*>(st)) {
            scanExprStores(v->value.get());
            if (v->var_name.find('.') == std::string::npos) notePointerAssign(v->var_name, v->value.get());
        }
        else if (auto r = dynamic_cast<ReturnStmt*>(st)) {
            scanExprStores(r->value.get());
            const std::string local = r->value ? pointsToLocal(r->value.get()) : "";
            if (!local.empty() && isCallTo(r->value.get(), "pycpp::borrow"))
                report(true, "E0120", "this returns a pointer to the object owned by the local box '" + local + "'",
                       r->value.get(), "'" + local + "' frees its object when the function returns, so the pointer would dangle",
                       "return the box itself (change the return type to box[T]); the caller then owns the object");
            else if (!local.empty())
                report(true, "E0120", "this returns a pointer to the local '" + local + "'", r->value.get(),
                       "'" + local + "' is destroyed when the function returns, so the pointer would dangle",
                       "return the value itself, or a box[T] / shared[T] that owns the object");
            else if (auto id = dynamic_cast<Identifier*>(r->value.get());
                     id && ptr_to_local.count(id->name) && !ptr_elsewhere.count(id->name))
                report(true, "E0120", "'" + id->name + "' points to a local variable, so it dangles once returned",
                       r->value.get(), "every value given to '" + id->name + "' is the address of a local of this function",
                       "return the value itself, or a box[T] / shared[T] that owns the object");
        }
        else if (auto i = dynamic_cast<IfStmt*>(st)) {
            scanExprStores(i->condition.get());
            scan(i->then_branch);
            for (auto& e : i->elif_branches) { scanExprStores(e.first.get()); scan(e.second); }
            scan(i->else_branch);
        }
        else if (auto w = dynamic_cast<WhileStmt*>(st)) { scan(w->body); scan(w->else_body); }
        else if (auto f = dynamic_cast<ForStmt*>(st)) {
            checkIteration(f);
            scan(f->body);
            scan(f->else_body);
        }
        else if (auto b = dynamic_cast<Block*>(st)) scan(b->statements);
        else if (auto u = dynamic_cast<UnsafeBlock*>(st)) scan(u->body);
        else if (auto t = dynamic_cast<TryStmt*>(st)) {
            scan(t->body);
            for (auto& h : t->handlers) scan(h.body);
            scan(t->else_body);
            scan(t->finally_body);
        }
        else if (auto m = dynamic_cast<MatchStmt*>(st)) { for (auto& c : m->cases) scan(c.body); }
        else if (auto wi = dynamic_cast<WithStmt*>(st)) scan(wi->body);
        else if (auto d = dynamic_cast<DeferStmt*>(st)) scan(d->body);
    }

    // ---- for x in xs: changing the size of xs inside the loop
    // Only changes that certainly happen are reported: a list grows or shrinks with append/insert/
    // extend/remove/pop/clear (its elements may move in memory); a dict or set loses an element with
    // pop/popitem/remove/clear (the loop may stand on it). d[k] = v or s.add(x) may not change the
    // size at all, so they are not reported.
    bool certainlyResizes(const std::string& container_type, const std::string& method) {
        static const std::set<std::string> list_methods = { "append", "insert", "extend", "remove", "pop", "clear" };
        static const std::set<std::string> dict_methods = { "pop", "popitem", "clear" };
        static const std::set<std::string> set_methods = { "remove", "pop", "clear" };
        if (starts(container_type, "std::vector<")) return list_methods.count(method) > 0;
        if (starts(container_type, "std::map<")) return dict_methods.count(method) > 0;
        if (starts(container_type, "std::set<")) return set_methods.count(method) > 0;
        return method == "clear";
    }

    bool modifies(Stmt* st, const std::string& path, const std::string& type, std::string& how) {
        if (auto es = dynamic_cast<ExprStmt*>(st)) {
            Expr* e = es->expr.get();
            if (auto c = dynamic_cast<CallExpr*>(e); c && !c->is_subscript)
                if (auto m = dynamic_cast<MemberAccess*>(c->callee.get());
                    m && pathOf(m->object.get()) == path && certainlyResizes(type, m->member)) {
                    how = path + "." + m->member + "()";
                    return true;
                }
            if (auto b = dynamic_cast<BinaryOp*>(e)) {
                if (b->op == "=" && pathOf(b->left.get()) == path) {
                    how = "assigning a new value to " + path;
                    return true;
                }
                if ((b->op == "+=" || b->op == "*=") && pathOf(b->left.get()) == path && starts(type, "std::vector<")) {
                    how = path + " " + b->op + " ...";
                    return true;
                }
            }
        }
        if (auto d = dynamic_cast<DelStmt*>(st))
            for (auto& t : d->targets)
                if (auto sub = dynamic_cast<CallExpr*>(t.get()); sub && sub->is_subscript && pathOf(sub->callee.get()) == path) {
                    how = "del " + path + "[...]";
                    return true;
                }
        return false;
    }

    void scanForModification(const std::vector<std::unique_ptr<Stmt>>& body, const std::string& path,
                             const std::string& type) {
        for (size_t i = 0; i < body.size(); ++i) {
            Stmt* st = body[i].get();
            std::string how;
            if (modifies(st, path, type, how)) {
                // leaving the loop right after the change is safe: the loop never advances again
                Stmt* next = i + 1 < body.size() ? body[i + 1].get() : nullptr;
                const bool leaves = next && (dynamic_cast<BreakStmt*>(next) || dynamic_cast<ReturnStmt*>(next) ||
                                             dynamic_cast<RaiseStmt*>(next));
                if (!leaves)
                    report(true, "E0121", "'" + path + "' changes size (" + how + ") while the loop goes through it", st,
                           "the loop's position in '" + path + "' becomes invalid (in C++ this is undefined behaviour)",
                           "loop over a copy (for x in list(" + path + "):), collect the changes and apply them after the "
                           "loop, or `break` right after the change");
                continue;
            }
            if (auto i2 = dynamic_cast<IfStmt*>(st)) {
                scanForModification(i2->then_branch, path, type);
                for (auto& e : i2->elif_branches) scanForModification(e.second, path, type);
                scanForModification(i2->else_branch, path, type);
            }
            else if (auto w = dynamic_cast<WhileStmt*>(st)) scanForModification(w->body, path, type);
            else if (auto f = dynamic_cast<ForStmt*>(st)) scanForModification(f->body, path, type);
            else if (auto b = dynamic_cast<Block*>(st)) scanForModification(b->statements, path, type);
            else if (auto t = dynamic_cast<TryStmt*>(st)) {
                scanForModification(t->body, path, type);
                for (auto& h : t->handlers) scanForModification(h.body, path, type);
            }
            else if (auto m = dynamic_cast<MatchStmt*>(st)) { for (auto& c : m->cases) scanForModification(c.body, path, type); }
            else if (auto wi = dynamic_cast<WithStmt*>(st)) scanForModification(wi->body, path, type);
        }
    }

    void checkIteration(ForStmt* f) {
        Expr* it = f->iterable.get();
        if (auto c = dynamic_cast<CallExpr*>(it); c && !c->is_subscript && c->arguments.empty())   // d.items(), d.keys()
            if (auto m = dynamic_cast<MemberAccess*>(c->callee.get());
                m && (m->member == "items" || m->member == "keys" || m->member == "values"))
                it = m->object.get();
        const std::string path = pathOf(it);
        if (path.empty() || path == "self") return;
        const std::string type = typeOfPlace(it);
        if (!type.empty() && !starts(type, "std::vector<") && !starts(type, "std::map<") && !starts(type, "std::set<"))
            return;   // a str, a range, a user class with its own iteration
        if (type.empty() && !isGlobal(path) && path.find('.') == std::string::npos && !isLocal(path)) return;
        scanForModification(f->body, path, type);
    }

    // ---- leaks: a local that holds memory from mem.alloc and never lets go of it
    void findLeaks() {
        // owners
        std::function<void(const std::vector<std::unique_ptr<Stmt>>&)> collect = [&](const std::vector<std::unique_ptr<Stmt>>& body) {
            for (auto& st : body) {
                pycpp::forEachExprInStmt(st.get(), [&](Expr* e) {
                    auto b = dynamic_cast<BinaryOp*>(e);
                    if (b && b->op == "=" && isMemCall(b->right.get(), "alloc"))
                        if (auto id = dynamic_cast<Identifier*>(b->left.get()); id && isLocal(id->name) && !owners.count(id->name))
                            owners[id->name] = { b->right->line, b->right->column, b->right.get() };
                });
                if (auto v = dynamic_cast<VarDecl*>(st.get()); v && isMemCall(v->value.get(), "alloc") &&
                    v->var_name.find('.') == std::string::npos && !owners.count(v->var_name))
                    owners[v->var_name] = { v->value->line, v->value->column, v->value.get() };
                // nested statements
                if (auto i = dynamic_cast<IfStmt*>(st.get())) {
                    collect(i->then_branch);
                    for (auto& e : i->elif_branches) collect(e.second);
                    collect(i->else_branch);
                }
                else if (auto w = dynamic_cast<WhileStmt*>(st.get())) collect(w->body);
                else if (auto f = dynamic_cast<ForStmt*>(st.get())) collect(f->body);
                else if (auto bl = dynamic_cast<Block*>(st.get())) collect(bl->statements);
                else if (auto u = dynamic_cast<UnsafeBlock*>(st.get())) collect(u->body);
                else if (auto t = dynamic_cast<TryStmt*>(st.get())) {
                    collect(t->body);
                    for (auto& h : t->handlers) collect(h.body);
                    collect(t->else_body);
                    collect(t->finally_body);
                }
                else if (auto m = dynamic_cast<MatchStmt*>(st.get())) { for (auto& c : m->cases) collect(c.body); }
                else if (auto wi = dynamic_cast<WithStmt*>(st.get())) collect(wi->body);
            }
        };
        collect(fn->body);
        if (owners.empty()) return;

        // what lets go of the memory: mem.free, return, storing it, handing it to a function
        auto handles = [&](const std::string& name) { auto it = owners.find(name); if (it != owners.end()) it->second.handled = true; };
        auto mentions = [&](Expr* e, const std::string& name) {
            bool found = false;
            pycpp::forEachExpr(e, [&](Expr* x) { if (auto id = dynamic_cast<Identifier*>(x); id && id->name == name) found = true; });
            return found;
        };
        std::function<void(Stmt*)> visit = [&](Stmt* st) {
            if (auto r = dynamic_cast<ReturnStmt*>(st))
                for (auto& [name, o] : owners) if (r->value && mentions(r->value.get(), name)) o.handled = true;
            if (auto v = dynamic_cast<VarDecl*>(st); v && v->value)
                if (auto id = dynamic_cast<Identifier*>(v->value.get()); id && owners.count(id->name)) {   // q = p: q owns it now
                    handles(id->name);
                    if (v->var_name.find('.') != std::string::npos || !isLocal(v->var_name)) return;
                    if (!owners.count(v->var_name)) owners[v->var_name] = { v->line, v->column, v, false };
                }
            pycpp::forEachExprInStmt(st, [&](Expr* e) {
                if (auto c = dynamic_cast<CallExpr*>(e); c && !c->is_subscript) {
                    if (isMemCall(c, "free")) {
                        for (auto& a : c->arguments) if (auto id = dynamic_cast<Identifier*>(a.get())) handles(id->name);
                        return;
                    }
                    auto m = dynamic_cast<MemberAccess*>(c->callee.get());
                    const bool stores = m && (m->member == "append" || m->member == "insert" || m->member == "add" ||
                                              m->member == "setdefault" || m->member == "extend");
                    if (stores || !strict)
                        for (auto& a : c->arguments) if (auto id = dynamic_cast<Identifier*>(a.get())) handles(id->name);
                }
                if (auto b = dynamic_cast<BinaryOp*>(e); b && b->op == "=") {
                    if (auto id = dynamic_cast<Identifier*>(b->right.get()); id && owners.count(id->name)) {
                        handles(id->name);
                        if (auto to = dynamic_cast<Identifier*>(b->left.get()); to && isLocal(to->name) && !owners.count(to->name))
                            owners[to->name] = { b->line, b->column, b, false };
                    }
                }
                if (auto l = dynamic_cast<ListLiteral*>(e))
                    for (auto& x : l->elements) if (auto id = dynamic_cast<Identifier*>(x.get())) handles(id->name);
                if (auto t = dynamic_cast<TupleLiteral*>(e))
                    for (auto& x : t->elements) if (auto id = dynamic_cast<Identifier*>(x.get())) handles(id->name);
                if (auto d = dynamic_cast<DictLiteral*>(e))
                    for (auto& kv : d->items) if (auto id = dynamic_cast<Identifier*>(kv.second.get())) handles(id->name);
                if (auto lam = dynamic_cast<Lambda*>(e))
                    for (auto& [name, o] : owners) if (mentions(lam->body.get(), name)) o.handled = true;
            });
        };
        std::function<void(const std::vector<std::unique_ptr<Stmt>>&)> walk = [&](const std::vector<std::unique_ptr<Stmt>>& body) {
            for (auto& st : body) {
                visit(st.get());
                if (auto i = dynamic_cast<IfStmt*>(st.get())) {
                    walk(i->then_branch);
                    for (auto& e : i->elif_branches) walk(e.second);
                    walk(i->else_branch);
                }
                else if (auto w = dynamic_cast<WhileStmt*>(st.get())) walk(w->body);
                else if (auto f = dynamic_cast<ForStmt*>(st.get())) walk(f->body);
                else if (auto bl = dynamic_cast<Block*>(st.get())) walk(bl->statements);
                else if (auto u = dynamic_cast<UnsafeBlock*>(st.get())) walk(u->body);
                else if (auto t = dynamic_cast<TryStmt*>(st.get())) {
                    walk(t->body);
                    for (auto& h : t->handlers) walk(h.body);
                    walk(t->else_body);
                    walk(t->finally_body);
                }
                else if (auto m = dynamic_cast<MatchStmt*>(st.get())) { for (auto& c : m->cases) walk(c.body); }
                else if (auto wi = dynamic_cast<WithStmt*>(st.get())) walk(wi->body);
                else if (auto d = dynamic_cast<DeferStmt*>(st.get())) walk(d->body);
            }
        };
        // an alias found late can be handled early, so repeat until nothing changes
        for (int round = 0; round < 4; ++round) walk(fn->body);

        for (auto& [name, o] : owners) {
            if (o.handled) continue;
            Identifier at;
            at.line = o.line;
            at.column = o.column;
            report(strict, strict ? "E0125" : "W0011",
                   "the memory allocated for '" + name + "' is never freed", o.at ? o.at : &at,
                   "'" + name + "' is never passed to mem.free, returned, or stored anywhere" +
                       std::string(strict ? " (with --borrow-check, passing it to a function only lends it)" : ""),
                   "write `defer mem.free(" + name + ")` right after allocating it, or use box[T], which frees itself");
        }
    }

    // ---------------------------------------------------------------- entry point
    void check() {
        for (auto& p : fn->parameters) {
            if (p.name == "self") continue;
            local_types[p.name] = A.typeToString(p.type.get());
            param_passing[p.name] = SemanticAnalyzer::passingOf(p.type.get());
        }
        collectLocals(fn->body);
        scan(fn->body);
        run(fn->body, Flow{});
        findLeaks();
    }
};

void SemanticAnalyzer::checkLifetimes(FunctionDef* func) {
    if (!func) return;
    LifetimeChecker checker(*this, func);
    checker.check();
}
