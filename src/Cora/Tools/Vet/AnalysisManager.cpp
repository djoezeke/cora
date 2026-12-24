/**
 * @file AnalysisManager.cpp
 * @brief Implements rule selection, pass signatures, cache probing, and tiered
 *        execution planning.
 */
#include <Cora/Tools/Vet/AnalysisManager.h>

#include <algorithm>
#include <sstream>
#include <string_view>

namespace cora::vet {
namespace {

[[nodiscard]] bool ruleActive(const AnalysisConfig& config,
                              const RuleMetadata& metadata) {
    if (!config.rule_enabled(metadata.id)) {
        return false;
    }
    if (const auto category = config.category_override(metadata.category);
        category && !*category && !config.has_severity_override(metadata.id)) {
        return false;
    }
    return config.severity_for(metadata.id, metadata.default_severity) !=
           Severity::Allow;
}

[[nodiscard]] std::string joinRuleIds(const std::vector<SelectedRule>& rules) {
    std::vector<std::string> ids;
    ids.reserve(rules.size());
    for (const SelectedRule& rule : rules) {
        ids.push_back(rule.metadata.id);
    }
    std::sort(ids.begin(), ids.end());
    std::string joined;
    for (std::size_t index = 0; index < ids.size(); ++index) {
        if (index != 0) {
            joined += ',';
        }
        joined += ids[index];
    }
    return joined;
}

[[nodiscard]] ByteRange clampedRange(const SessionFile& file,
                                     ByteRange range) {
    std::uint32_t size = 0;
    if (file.ast != nullptr) {
        size = static_cast<std::uint32_t>(file.ast->source.size());
    }
    range.start = std::min(range.start, size);
    range.end = std::min(range.end, size);
    if (range.end < range.start) {
        range.end = range.start;
    }
    return range;
}

}  // namespace

AnalysisManager::AnalysisManager(const AnalysisRegistry& registry,
                                 const AnalysisConfig& config,
                                 AnalysisDatabase& database)
    : registry_(registry), config_(config), database_(database) {}

std::vector<SelectedRule> AnalysisManager::active_rules(RuleTier tier) const {
    std::vector<SelectedRule> result;
    for (const auto& rule : registry_.all()) {
        if (!rule) {
            continue;
        }
        RuleMetadata metadata = rule->metadata();
        if (metadata.tier != tier || !ruleActive(config_, metadata)) {
            continue;
        }
        SelectedRule selected;
        selected.rule = rule.get();
        selected.severity =
            config_.severity_for(metadata.id, metadata.default_severity);
        metadata.default_severity = selected.severity;
        selected.metadata = std::move(metadata);
        result.push_back(std::move(selected));
    }
    return result;
}

std::vector<SelectedRule> AnalysisManager::active_rules() const {
    std::vector<SelectedRule> result;
    for (const RuleTier tier :
         {RuleTier::Ast, RuleTier::Sema, RuleTier::Air}) {
        std::vector<SelectedRule> tier_rules = active_rules(tier);
        result.insert(result.end(),
                      std::make_move_iterator(tier_rules.begin()),
                      std::make_move_iterator(tier_rules.end()));
    }
    return result;
}

std::string AnalysisManager::pass_signature(
    RuleTier tier, const std::vector<SelectedRule>& rules) {
    std::ostringstream out;
    out << tierName(tier) << ":v1:" << joinRuleIds(rules);
    return out.str();
}

AnalysisKey AnalysisManager::file_key(const SessionFile& file,
                                      const std::string& pass) {
    AnalysisKey key;
    key.content = file.content_hash;
    key.pass = pass;
    return key;
}

AnalysisKey AnalysisManager::nav_key(const AnalysisSession& session,
                                     const NavView& nav,
                                     const std::string& pass) {
    AnalysisKey key;
    const SessionFile* file = session.file(nav.file_id);
    ContentHash content = file != nullptr ? file->content_hash
                                          : ContentHash{};
    const ByteRange range =
        clampedRange(file != nullptr ? *file : SessionFile{}, nav.range);
    const std::string_view source = session.sourceManager().get_source_view(
        nav.file_id);
    const std::string_view slice =
        range.start <= source.size()
            ? source.substr(range.start,
                            std::min<std::size_t>(range.end, source.size()) -
                                range.start)
            : std::string_view{};
    content = hash_combine(content, hash_bytes(slice));
    content = hash_combine(
        content, hash_bytes(nav.name + ':' + std::to_string(range.start) +
                            ':' + std::to_string(range.end)));
    key.content = content;
    key.pass = pass;
    return key;
}

AnalysisKey AnalysisManager::air_key(const AnalysisSession& session,
                                     const NavView& nav,
                                     const air::Function& function,
                                     const std::string& pass) {
    AnalysisKey key;
    const SessionFile* file = session.file(nav.file_id);
    ContentHash content = file != nullptr ? file->content_hash
                                          : ContentHash{};
    content = hash_combine(content, hash_bytes(function.name));
    content = hash_combine(content,
                           hash_bytes("air:" + std::to_string(function.module) +
                                      ':' + std::to_string(function.decl)));
    content = hash_combine(
        content,
        hash_bytes(std::to_string(function.body.locals.size()) + ':' +
                   std::to_string(function.body.blocks.size()) + ':' +
                   std::to_string(function.body.statements.size()) + ':' +
                   std::to_string(function.body.rvalues.size())));
    // Mix the textual CFG summary so edits inside a function with the same
    // block/statement counts still invalidate the cache.
    std::string summary;
    summary.reserve(function.body.statements.size() * 8 +
                    function.body.blocks.size() * 8);
    for (const air::BasicBlock& block : function.body.blocks) {
        summary += std::to_string(block.statements.start);
        summary += '/';
        summary += std::to_string(block.statements.count);
        summary += '/';
        summary += std::to_string(static_cast<unsigned>(block.terminator.kind));
        summary += '/';
        summary += std::to_string(block.terminator.a);
        summary += '/';
        summary += std::to_string(block.terminator.b);
        summary += '/';
        summary += std::to_string(block.terminator.c);
        summary += '/';
        summary += std::to_string(block.terminator.d);
        summary += ';';
    }
    for (const air::Statement& statement : function.body.statements) {
        summary += std::to_string(static_cast<unsigned>(statement.kind));
        summary += ',';
        summary += std::to_string(statement.a);
        summary += ',';
        summary += std::to_string(statement.b);
        summary += ';';
    }
    content = hash_combine(content, hash_bytes(summary));
    key.content = content;
    key.pass = pass;
    return key;
}

AnalysisPlan AnalysisManager::build_plan(
    const AnalysisSession& session) const {
    AnalysisPlan plan;
    const std::vector<SelectedRule> ast_rules = active_rules(RuleTier::Ast);
    const std::vector<SelectedRule> sema_rules = active_rules(RuleTier::Sema);
    const std::vector<SelectedRule> air_rules = active_rules(RuleTier::Air);
    const std::string ast_pass = pass_signature(RuleTier::Ast, ast_rules);
    const std::string sema_pass =
        pass_signature(RuleTier::Sema, sema_rules);
    const std::string air_pass = pass_signature(RuleTier::Air, air_rules);

    for (const SessionFile& file : session.files()) {
        if (config_.is_excluded(file.path) || file.ast == nullptr) {
            continue;
        }
        if (!ast_rules.empty()) {
            FileAnalysisTask task;
            task.file = &file;
            task.cache_key = file_key(file, ast_pass);
            task.rules = ast_rules;
            if (auto cached = database_.lookup(task.cache_key)) {
                task.cache_hit = true;
                task.cached_findings = std::move(cached->findings);
            }
            plan.files.push_back(std::move(task));
        }
    }

    for (const NavView& nav : session.navs()) {
        const SessionFile* file = session.file(nav.file_id);
        if (file == nullptr || config_.is_excluded(file->path)) {
            continue;
        }
        if (!sema_rules.empty()) {
            NavAnalysisTask task;
            task.nav = nav.index;
            task.cache_key = nav_key(session, nav, sema_pass);
            task.rules = sema_rules;
            if (auto cached = database_.lookup(task.cache_key)) {
                task.cache_hit = true;
                task.cached_findings = std::move(cached->findings);
            }
            plan.navs.push_back(std::move(task));
        }
    }

    const air::Module* air = session.air_module();
    if (air != nullptr && !air_rules.empty()) {
        for (std::uint32_t index = 0;
             index < static_cast<std::uint32_t>(air->functions.size());
             ++index) {
            const air::Function& function = air->functions[index];
            if (function.is_extern) {
                continue;
            }
            const NavView* nav =
                session.nav_for_cir_decl(function.module, function.decl);
            if (nav == nullptr) {
                // Fall back to a declaration with the same qualified/simple
                // name in the owning module.
                for (const NavView& candidate : session.navs()) {
                    const SessionFile* file = session.file(candidate.file_id);
                    if (file == nullptr ||
                        file->module_index != function.module) {
                        continue;
                    }
                    if (candidate.name == function.name ||
                        function.name.ends_with("::" + candidate.name)) {
                        nav = &candidate;
                        break;
                    }
                }
            }
            if (nav == nullptr) {
                continue;
            }
            const SessionFile* file = session.file(nav->file_id);
            if (file == nullptr || config_.is_excluded(file->path)) {
                continue;
            }
            AirFunctionTask task;
            task.nav = nav->index;
            task.function_index = index;
            task.cache_key = air_key(session, *nav, function, air_pass);
            task.rules = air_rules;
            if (auto cached = database_.lookup(task.cache_key)) {
                task.cache_hit = true;
                task.cached_findings = std::move(cached->findings);
            }
            plan.air_functions.push_back(std::move(task));
        }
    }
    return plan;
}

}  // namespace cora::vet
