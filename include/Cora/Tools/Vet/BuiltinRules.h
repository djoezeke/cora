/**
 * @file BuiltinRules.h
 * @brief Declares the built-in CoraVet rule registration hook and rule classes.
 */
#ifndef CORA_TOOLS_VET_BUILTIN_RULES_H
#define CORA_TOOLS_VET_BUILTIN_RULES_H

#include <Cora/Tools/Vet/AnalysisRegistry.h>

namespace cora::vet {

// Correctness
class SelfAssignRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    NodeInterestMask node_interest_mask() const noexcept override;
    void run_ast(AnalysisContext& context, ast::NodeIndex node) const override;
};

class UnusedResultRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    void run_sema(AnalysisContext& context, NavIndex nav) const override;
};

class UnreachableCodeRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    void run_air(AnalysisContext& context, NavIndex nav,
                 const Air& air) const override;
};

// Suspicious
class EmptyBlockRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    NodeInterestMask node_interest_mask() const noexcept override;
    void run_ast(AnalysisContext& context, ast::NodeIndex node) const override;
};

class ShadowedBindingRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    void run_sema(AnalysisContext& context, NavIndex nav) const override;
};

class UnusedVariableRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    void run_sema(AnalysisContext& context, NavIndex nav) const override;
};

class DeadStoreRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    void run_air(AnalysisContext& context, NavIndex nav,
                 const Air& air) const override;
};

// Style
class CollapsibleIfRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    NodeInterestMask node_interest_mask() const noexcept override;
    void run_ast(AnalysisContext& context, ast::NodeIndex node) const override;
};

class BoolComparisonRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    NodeInterestMask node_interest_mask() const noexcept override;
    void run_ast(AnalysisContext& context, ast::NodeIndex node) const override;
};

class RedundantElseRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    NodeInterestMask node_interest_mask() const noexcept override;
    void run_ast(AnalysisContext& context, ast::NodeIndex node) const override;
};

// Performance
class AllocInLoopRule final : public AnalysisRule {
   public:
    RuleMetadata metadata() const override;
    void run_air(AnalysisContext& context, NavIndex nav,
                 const Air& air) const override;
};

}  // namespace cora::vet

#endif  // CORA_TOOLS_VET_BUILTIN_RULES_H
