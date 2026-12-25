/**
 * @file ValidationPass.cpp
 * @brief Implements validation of the typed CFG contract before AIR assembly.
 */
#include "ValidationPass.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace cora::sema {

using diag::DiagID;

namespace {

/// @brief Checks that a body satisfies the AIR structural contract.
class BodyValidator {
   public:
    BodyValidator(Analyzer& analyzer, const air::Body& body)
        : m_a(analyzer), m_body(body) {}

    [[nodiscard]] bool run(const air::Function* function) {
        if (!check(!m_body.blocks.empty(), "no entry block")) {
            return false;
        }
        if (!check(m_body.locals.size() > m_body.arg_count,
                   "missing locals")) {
            return false;
        }
        if (function != nullptr) {
            const TypeKey& signature =
                m_a.pool.type(function->type).key;
            if (!check(signature.tag == TypeTag::Function,
                       "function type expected") ||
                !check(m_body.arg_count == signature.params.size(),
                       "parameter count differs from the signature") ||
                !check(m_body.locals[0].type == signature.return_type,
                       "result local has the wrong type")) {
                return false;
            }
            for (std::size_t index = 0;
                 index < signature.params.size() &&
                 index < m_body.arg_count;
                 ++index) {
                if (!check(m_body.locals[index + 1].type ==
                               signature.params[index],
                           "parameter local has the wrong type")) {
                    return false;
                }
            }
        }
        for (const air::Local& local : m_body.locals) {
            const TypeTag tag = m_a.pool.type(local.type).key.tag;
            if (!check(tag != TypeTag::ComptimeInt &&
                           tag != TypeTag::ComptimeFloat &&
                           tag != TypeTag::Invalid &&
                           tag != TypeTag::Error,
                       "local without a runtime type")) {
                return false;
            }
        }
        if (!check(m_body.statement_src.size() == m_body.statements.size(),
                   "statement sources out of step") ||
            !check(m_body.terminator_src.size() == m_body.blocks.size(),
                   "terminator sources out of step") ||
            !check(m_body.local_src.size() == m_body.locals.size(),
                   "local sources out of step")) {
            return false;
        }
        for (air::PlaceId id = 0; id < m_body.places.size(); ++id) {
            if (!place(id)) {
                return false;
            }
        }
        for (const air::Statement& step : m_body.statements) {
            if (!statement(step)) {
                return false;
            }
        }
        for (const air::BasicBlock& block : m_body.blocks) {
            if (!check(static_cast<std::size_t>(block.statements.start) +
                               block.statements.count <=
                           m_body.statements.size(),
                       "statement range out of bounds") ||
                !terminator(block.terminator)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] const std::string& message() const noexcept {
        return m_message;
    }

   private:
    bool check(bool condition, const char* message) {
        if (!condition && m_message.empty()) {
            m_message = message;
        }
        return condition;
    }

    [[nodiscard]] bool isUsize(TypeId type) const {
        return m_a.pool.type(type).key.tag == TypeTag::UInt &&
               m_a.pool.describe(type) == "usize";
    }

    bool place(air::PlaceId id) {
        const air::Place& target = m_body.places[id];
        if (!check(target.local < m_body.locals.size(),
                   "place of no local") ||
            !check(static_cast<std::size_t>(target.path.start) +
                           target.path.count <=
                       m_body.projections.size(),
                   "place path out of bounds")) {
            return false;
        }
        TypeId current = m_body.locals[target.local].type;
        for (std::uint32_t index = 0; index < target.path.count; ++index) {
            const air::Projection& step =
                m_body.projections[target.path.start + index];
            TypeId next = 0;
            switch (step.kind) {
                case air::ProjectionKind::Deref: {
                    const TypeKey& key = m_a.pool.type(current).key;
                    if (!check(key.tag == TypeTag::Reference ||
                                   key.tag == TypeTag::Pointer,
                               "dereference of a non-pointer")) {
                        return false;
                    }
                    next = key.element;
                    break;
                }
                case air::ProjectionKind::Field: {
                    const auto& fields = m_a.pool.fields(current);
                    if (!check(step.arg < fields.size(), "no such field")) {
                        return false;
                    }
                    next = fields[step.arg].type;
                    break;
                }
                case air::ProjectionKind::Index:
                    if (!check(
                            m_a.pool.type(current).key.tag == TypeTag::Array ||
                                m_a.pool.type(current).key.tag ==
                                    TypeTag::Slice,
                            "index into a non-array") ||
                        !check(step.arg < m_body.locals.size() &&
                                   isUsize(m_body.locals[step.arg].type),
                               "index local is not a usize")) {
                        return false;
                    }
                    next = m_a.pool.type(current).key.element;
                    break;
            }
            if (!check(next == step.type,
                       "projection has the wrong type")) {
                return false;
            }
            current = next;
        }
        return check(current == target.type, "place has the wrong type");
    }

    [[nodiscard]] bool operandIndex(std::uint32_t bits) const {
        const air::Operand value{bits};
        if (value.kind() == air::OperandKind::Const) {
            return value.id() < m_body.constants.size();
        }
        return value.id() < m_body.places.size();
    }

    [[nodiscard]] bool rvalue(const air::Rvalue& value) const {
        switch (value.kind) {
            case air::RvalueKind::Use:
            case air::RvalueKind::Unary:
                return operandIndex(value.a);
            case air::RvalueKind::Ref:
            case air::RvalueKind::RawRef:
            case air::RvalueKind::Len:
                return value.a < m_body.places.size();
            case air::RvalueKind::Binary:
                return operandIndex(value.a) && operandIndex(value.b);
            case air::RvalueKind::Cast:
                return operandIndex(value.a);
            case air::RvalueKind::Aggregate: {
                if (static_cast<std::size_t>(value.a) + value.c >
                    m_body.operands.size()) {
                    return false;
                }
                for (std::uint32_t index = 0; index < value.c; ++index) {
                    if (!operandIndex(m_body.operands[value.a + index].bits)) {
                        return false;
                    }
                }
                return true;
            }
            case air::RvalueKind::Slice:
                return value.a < m_body.places.size() &&
                       operandIndex(value.b) && operandIndex(value.c);
        }
        return false;
    }

    [[nodiscard]] bool statement(const air::Statement& step) const {
        if (step.kind != air::StatementKind::Assign) {
            return step.a < m_body.locals.size();
        }
        if (step.a >= m_body.places.size() ||
            step.b >= m_body.rvalues.size()) {
            return false;
        }
        return rvalue(m_body.rvalues[step.b]);
    }

    [[nodiscard]] bool terminator(const air::Terminator& exit) const {
        switch (exit.kind) {
            case air::TerminatorKind::Goto:
                return exit.a < m_body.blocks.size();
            case air::TerminatorKind::Switch: {
                if (!operandIndex(exit.a)) {
                    return false;
                }
                if (static_cast<std::size_t>(exit.b) + exit.c >
                    m_body.cases.size()) {
                    return false;
                }
                for (std::uint32_t index = 0; index < exit.c; ++index) {
                    if (m_body.cases[exit.b + index].target >=
                        m_body.blocks.size()) {
                        return false;
                    }
                }
                return exit.d < m_body.blocks.size();
            }
            case air::TerminatorKind::Call: {
                if (exit.a >= m_body.calls.size()) {
                    return false;
                }
                const air::Call& call = m_body.calls[exit.a];
                if (call.kind == air::CalleeKind::Direct) {
                    if (call.callee >= m_a.out.functions.size()) {
                        return false;
                    }
                } else if (!operandIndex(call.callee)) {
                    return false;
                }
                if (static_cast<std::size_t>(call.args.start) +
                        call.args.count >
                    m_body.operands.size()) {
                    return false;
                }
                for (std::uint32_t index = 0; index < call.args.count;
                     ++index) {
                    if (!operandIndex(
                            m_body.operands[call.args.start + index].bits)) {
                        return false;
                    }
                }
                return call.result < m_body.places.size() &&
                       call.next < m_body.blocks.size();
            }
            case air::TerminatorKind::Assert:
                return operandIndex(exit.a) &&
                       exit.b < m_body.blocks.size();
            case air::TerminatorKind::Return:
            case air::TerminatorKind::Unreachable:
                return true;
        }
        return false;
    }

    Analyzer& m_a;
    const air::Body& m_body;
    std::string m_message;
};

}  // namespace

void SemanticValidationPass::run(std::uint32_t decl, const Ctx& ctx,
                                 CheckedBody& checked) {
    if (!checked.built || checked.poisoned) {
        return;
    }
    const air::Function* function = nullptr;
    if (decl < m_a.decls.size()) {
        const DeclInfo& info = m_a.decls[decl];
        if (info.air != air::c_no_id &&
            info.air < m_a.out.functions.size()) {
            function = &m_a.out.functions[info.air];
            if (function->type == 0) {
                function = nullptr;
            }
        }
    }
    if (function == nullptr && decl < m_a.decls.size()) {
        const DeclInfo& info = m_a.decls[decl];
        if (info.type != 0) {
            // Validate against the declaration signature even when the AIR
            // function record is not available yet.
            air::Function synthetic;
            synthetic.type = info.type;
            BodyValidator validator(m_a, checked.body);
            if (!validator.run(&synthetic)) {
                m_a.error(DiagID::err_invalid_operation,
                          ctx.at(cir::VOID_REF),
                          "malformed semantic output: " +
                              validator.message());
                checked.poisoned = true;
            }
            return;
        }
    }
    BodyValidator validator(m_a, checked.body);
    if (!validator.run(function)) {
        m_a.error(DiagID::err_invalid_operation, ctx.at(cir::VOID_REF),
                  "malformed semantic output: " + validator.message());
        checked.poisoned = true;
    }
}

}  // namespace cora::sema
