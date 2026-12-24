#include "../include/ast.h"

// ===== Parameter Implementation =====
Parameter::Parameter(std::string n, std::unique_ptr<Type> t, std::unique_ptr<Expr> dv)
    : name(std::move(n)), type(std::move(t)), default_value(std::move(dv)) {
}

// ===== MemberAccess Implementation =====
MemberAccess::MemberAccess(std::unique_ptr<Expr> obj, const std::string& mem, int ln, int col)
    : object(std::move(obj)), member(mem) {
    line = ln;
    column = col;
}

void MemberAccess::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

// ===== AST Node Accept Method Implementations =====

// Program
void Program::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

// ===== Type Accept Methods =====

void BasicType::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void PointerType::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void ListType::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void DictType::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

// ===== Expression Accept Methods =====

void IntLiteral::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void FloatLiteral::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void StringLiteral::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void BoolLiteral::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void NoneLiteral::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void Identifier::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void BinaryOp::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void UnaryOp::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void TernaryOp::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void CallExpr::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void ListLiteral::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void DictLiteral::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

// ===== Statement Accept Methods =====

void ExprStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void VarDecl::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void ReturnStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void PassStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void BreakStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void ContinueStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void IfStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void WhileStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void ForStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void Block::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void UnsafeBlock::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void FunctionDef::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void ClassDef::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void StructDef::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void TemplateDef::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void ConstexprDef::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void ImportStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void UseStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void MatchStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void TryStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void RaiseStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void DeferStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void Comprehension::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void FString::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void Lambda::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void TupleLiteral::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void WithStmt::accept(ASTVisitor& visitor) {   // fix.py3:with-accept
    visitor.visit(*this);
}

void UnpackStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void SliceExpr::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void DelStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void ChainedComparison::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void LinkStmt::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

void EnumDef::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

// ---- Walking the tree ----
void pycpp::forEachExpr(Expr* e, const std::function<void(Expr*)>& f) {
    if (!e) return;
    f(e);
    if (auto b = dynamic_cast<BinaryOp*>(e)) { forEachExpr(b->left.get(), f); forEachExpr(b->right.get(), f); }
    else if (auto u = dynamic_cast<UnaryOp*>(e)) forEachExpr(u->operand.get(), f);
    else if (auto t = dynamic_cast<TernaryOp*>(e)) {
        forEachExpr(t->condition.get(), f); forEachExpr(t->then_expr.get(), f); forEachExpr(t->else_expr.get(), f);
    }
    else if (auto c = dynamic_cast<CallExpr*>(e)) {
        forEachExpr(c->callee.get(), f);
        for (auto& a : c->arguments) forEachExpr(a.get(), f);
    }
    else if (auto m = dynamic_cast<MemberAccess*>(e)) forEachExpr(m->object.get(), f);
    else if (auto l = dynamic_cast<ListLiteral*>(e)) { for (auto& x : l->elements) forEachExpr(x.get(), f); }
    else if (auto tu = dynamic_cast<TupleLiteral*>(e)) { for (auto& x : tu->elements) forEachExpr(x.get(), f); }
    else if (auto d = dynamic_cast<DictLiteral*>(e)) {
        for (auto& kv : d->items) { forEachExpr(kv.first.get(), f); forEachExpr(kv.second.get(), f); }
    }
    else if (auto s = dynamic_cast<SliceExpr*>(e)) {
        forEachExpr(s->start.get(), f); forEachExpr(s->stop.get(), f); forEachExpr(s->step.get(), f);
    }
    else if (auto cc = dynamic_cast<ChainedComparison*>(e)) { for (auto& x : cc->operands) forEachExpr(x.get(), f); }
    else if (auto comp = dynamic_cast<Comprehension*>(e)) {
        forEachExpr(comp->element.get(), f);
        forEachExpr(comp->value.get(), f);
        for (auto& clause : comp->clauses) {
            forEachExpr(clause.iterable.get(), f);
            for (auto& cond : clause.conditions) forEachExpr(cond.get(), f);
        }
    }
    else if (auto fs = dynamic_cast<FString*>(e)) { for (auto& part : fs->parts) { forEachExpr(part.expr.get(), f); forEachExpr(part.spec_expr.get(), f); } }
    else if (auto lam = dynamic_cast<Lambda*>(e)) forEachExpr(lam->body.get(), f);
}

void pycpp::forEachExprInStmt(Stmt* s, const std::function<void(Expr*)>& f) {
    if (!s) return;
    auto body = [&](const std::vector<std::unique_ptr<Stmt>>& stmts) { for (auto& st : stmts) forEachExprInStmt(st.get(), f); };
    if (auto es = dynamic_cast<ExprStmt*>(s)) forEachExpr(es->expr.get(), f);
    else if (auto v = dynamic_cast<VarDecl*>(s)) forEachExpr(v->value.get(), f);
    else if (auto r = dynamic_cast<ReturnStmt*>(s)) forEachExpr(r->value.get(), f);
    else if (auto un = dynamic_cast<UnpackStmt*>(s)) {
        for (auto& t : un->targets) forEachExpr(t.get(), f);
        forEachExpr(un->value.get(), f);
    }
    else if (auto i = dynamic_cast<IfStmt*>(s)) {
        forEachExpr(i->condition.get(), f);
        body(i->then_branch);
        for (auto& el : i->elif_branches) { forEachExpr(el.first.get(), f); body(el.second); }
        body(i->else_branch);
    }
    else if (auto w = dynamic_cast<WhileStmt*>(s)) { forEachExpr(w->condition.get(), f); body(w->body); body(w->else_body); }
    else if (auto fo = dynamic_cast<ForStmt*>(s)) { forEachExpr(fo->iterable.get(), f); body(fo->body); body(fo->else_body); }
    else if (auto bl = dynamic_cast<Block*>(s)) body(bl->statements);
    else if (auto ub = dynamic_cast<UnsafeBlock*>(s)) body(ub->body);
    else if (auto fd = dynamic_cast<FunctionDef*>(s)) {
        for (auto& p : fd->parameters) forEachExpr(p.default_value.get(), f);
        body(fd->body);
    }
    else if (auto cd = dynamic_cast<ClassDef*>(s)) {
        for (auto& a : cd->attributes) forEachExprInStmt(a.get(), f);
        for (auto& m : cd->methods) forEachExprInStmt(m.get(), f);
    }
    else if (auto ma = dynamic_cast<MatchStmt*>(s)) {
        forEachExpr(ma->subject.get(), f);
        for (auto& c : ma->cases) { for (auto& p : c.patterns) forEachExpr(p.get(), f); body(c.body); }
    }
    else if (auto de = dynamic_cast<DeferStmt*>(s)) body(de->body);
    else if (auto dl = dynamic_cast<DelStmt*>(s)) { for (auto& t : dl->targets) forEachExpr(t.get(), f); }
    else if (auto tr = dynamic_cast<TryStmt*>(s)) {
        body(tr->body);
        for (auto& h : tr->handlers) body(h.body);
        body(tr->else_body);
        body(tr->finally_body);
    }
    else if (auto ra = dynamic_cast<RaiseStmt*>(s)) forEachExpr(ra->value.get(), f);
    else if (auto wi = dynamic_cast<WithStmt*>(s)) {
        for (auto& item : wi->items) forEachExpr(item.value.get(), f);
        body(wi->body);
    }
    else if (auto cx = dynamic_cast<ConstexprDef*>(s)) forEachExpr(cx->value.get(), f);
}

int pycpp::countNameUses(const std::vector<std::unique_ptr<Stmt>>& body, const std::string& name) {
    int n = 0;
    for (auto& st : body)
        forEachExprInStmt(st.get(), [&](Expr* e) {
            if (auto id = dynamic_cast<Identifier*>(e); id && id->name == name) ++n;
        });
    return n;
}
