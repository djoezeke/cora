/**
 * @file Argparse.h
 * @brief Command + Registry + Composite + Front Controller for a multi-command
 * tool, built on argparse.h (C++17).
 *
 * This header is self-contained: the public API and the small amount of
 * non-template machinery are inline, so no additional translation unit is
 * required.
 */
#ifndef CORA_DRIVER_ARGPARSE_H
#define CORA_DRIVER_ARGPARSE_H

#include <argparse/argparse.hpp>

#include <array>
#include <cstddef>
#include <exception>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace cora::driver {

inline constexpr std::size_t npos = static_cast<std::size_t>(-1);

//-------------------------------------------------------------------------
// Vocabulary
//-------------------------------------------------------------------------

/** @brief What the table knows about a command without building it. */
struct Meta {
    std::string_view name;
    std::string_view summary;
    std::string_view section = {};
    std::string_view aliases = {};
    bool hidden = false;
};

/** @brief What was built or run: lets tests prove laziness. */
struct Stats {
    int global_parsers = 0;
    int leaf_parsers = 0;
    int groups_entered = 0;
    int commands_run = 0;
    int help_rendered = 0;
};

/** @brief What every command receives: output streams and global options. */
struct Env {
    std::ostream& out;
    std::ostream& err;
    int verbosity = 0;
    bool quiet = false;
    std::string color = "auto";
    std::string directory;
    Stats stats;

    Env(std::ostream& output = std::cout, std::ostream& errors = std::cerr)
        : out(output), err(errors) {}
};

/** @brief A slice of argv. argv[0] is the name of the node that receives it. */
struct Argv {
    int argc;
    const char* const* argv;
};

class Application;

/** @brief One call down the tree: which node, what is left to parse, how to
 * print its name. */
struct Invocation {
    Env& env;
    Argv args;
    std::string path;
    const Application* app = nullptr;
};

using Handler = int (*)(Invocation&);

/** @brief The Command interface, as three function pointers chosen at compile
 * time. */
struct Ops {
    Handler run;
    Handler help;
    Handler check;
};

struct NameEntry {
    std::string_view text{};
    std::size_t index = 0;
};

/** @brief A Registry without its type: what the non-template code works with.
 */
struct TableView {
    const Meta* metas;
    std::size_t size;
    const NameEntry* names;
    std::size_t name_count;
    const Ops* ops;

    constexpr std::size_t find(std::string_view word) const noexcept {
        std::size_t low = 0;
        std::size_t high = name_count;
        while (low < high) {
            const std::size_t middle = low + (high - low) / 2;
            const std::string_view text = names[middle].text;
            if (text == word)
                return names[middle].index;
            if (text < word)
                low = middle + 1;
            else
                high = middle;
        }
        return npos;
    }
};

/**
 * @brief Application-specific global options shared by the root parser and
 *        every command parser.
 *
 * The framework does not prescribe which global options an application has.
 * Each application supplies its own implementation through
 * `Application::createGlobalOptions`.
 */
class GlobalOptions {
   public:
    virtual ~GlobalOptions() = default;

    /// @brief Declares the options on the root parser.
    virtual void declare(argparse::ArgumentParser& parser) = 0;

    /// @brief Declares the options on a command's global-options group.
    virtual void declare(argparse::ArgumentParser::ArgumentGroup& group) = 0;

    /// @brief Merges parsed values into the command environment.
    virtual void merge(Env& env) = 0;
};

struct AppInfo {
    std::string_view name;
    std::string_view version;
    std::string_view summary;
    /** @brief Optional: called for a command the table does not know. */
    bool (*external)(Env&, Argv, int&) = nullptr;
};

class Application {
   public:
    Application(AppInfo info, TableView table) noexcept
        : m_Info(info), m_Table(table) {}
    virtual ~Application() = default;

    int run(Env& env, int argc, const char* const* argv) const;
    int run(int argc, const char* const* argv, std::ostream& out = std::cout,
            std::ostream& err = std::cerr) const {
        Env env(out, err);
        return run(env, argc, argv);
    }
    int run(int argc, char** argv) const {
        return run(argc, static_cast<const char* const*>(argv));
    }

    /**
     * @brief Creates the application-specific global-option storage.
     *
     * Called once for the root parser and once for the selected command's
     * parser. The default implementation declares no global options.
     */
    [[nodiscard]] virtual std::unique_ptr<GlobalOptions> createGlobalOptions()
        const;

    int self_check(Env& env) const;

    constexpr const TableView& table() const noexcept { return m_Table; }
    constexpr const AppInfo& info() const noexcept { return m_Info; }

   protected:
    /**
     * @brief Rewrites argv before parsing, e.g. to map legacy syntax.
     *
     * @return Owned tokens with the program name first, or an empty vector to
     *         parse the original argv unchanged.
     */
    [[nodiscard]] virtual std::vector<std::string> normalizeArguments(
        int argc, const char* const* argv) const;

   private:
    AppInfo m_Info;
    TableView m_Table;
};

//-------------------------------------------------------------------------
// Compile-time table construction (constexpr, must live in header)
//-------------------------------------------------------------------------
namespace detail {
constexpr bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n';
}

constexpr std::size_t count_words(std::string_view text) noexcept {
    std::size_t count = 0;
    bool inside = false;
    for (const char c : text) {
        if (is_space(c)) {
            inside = false;
        } else if (!inside) {
            inside = true;
            ++count;
        }
    }
    return count;
}

constexpr std::string_view word(std::string_view text, std::size_t k) noexcept {
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && is_space(text[i]))
            ++i;
        const std::size_t start = i;
        while (i < text.size() && !is_space(text[i]))
            ++i;
        if (start == i)
            break;
        if (k == 0)
            return text.substr(start, i - start);
        --k;
    }
    return {};
}

constexpr bool valid_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > 32 || name[0] == '-')
        return false;
    for (const char c : name) {
        if (static_cast<unsigned char>(c) <= ' ' || c == 0x7f)
            return false;
    }
    return true;
}

template <std::size_t Names, std::size_t Nodes>
constexpr std::array<NameEntry, Names> build_names(
    const std::array<Meta, Nodes>& metas) noexcept {
    std::array<NameEntry, Names> table{};
    std::size_t n = 0;
    for (std::size_t i = 0; i < Nodes; ++i) {
        table[n++] = NameEntry{metas[i].name, i};
        const std::size_t aliases = count_words(metas[i].aliases);
        for (std::size_t k = 0; k < aliases; ++k) {
            table[n++] = NameEntry{word(metas[i].aliases, k), i};
        }
    }
    for (std::size_t i = 1; i < Names; ++i) {
        const NameEntry entry = table[i];
        std::size_t j = i;
        while (j > 0 && table[j - 1].text > entry.text) {
            table[j] = table[j - 1];
            --j;
        }
        table[j] = entry;
    }
    return table;
}

template <std::size_t Names>
constexpr bool names_valid(
    const std::array<NameEntry, Names>& names) noexcept {
    for (std::size_t i = 0; i < Names; ++i) {
        if (!valid_name(names[i].text))
            return false;
    }
    return true;
}

template <std::size_t Names>
constexpr bool names_unique(
    const std::array<NameEntry, Names>& names) noexcept {
    for (std::size_t i = 1; i < Names; ++i) {
        if (names[i - 1].text == names[i].text)
            return false;
    }
    return true;
}

//---------------------------------------------------------------------
// What a node must provide
//---------------------------------------------------------------------
template <typename N, typename = void>
struct is_group : std::false_type {};
template <typename N>
struct is_group<N, std::void_t<decltype(N::is_group_tag)>> : std::true_type {};

template <typename N, typename = void>
struct has_meta : std::false_type {};
template <typename N>
struct has_meta<N, std::void_t<decltype(N::meta)>>
    : std::is_same<std::remove_cv_t<std::remove_reference_t<decltype(N::meta)>>,
                   Meta> {};

template <typename N, typename = void>
struct has_options : std::false_type {};
template <typename N>
struct has_options<N, std::void_t<typename N::Options>>
    : std::integral_constant<
          bool, std::is_default_constructible<typename N::Options>::value &&
                    std::is_copy_assignable<typename N::Options>::value> {};

template <typename N, typename = void>
struct has_declare : std::false_type {};
template <typename N>
struct has_declare<N,
                   std::void_t<decltype(N::declare(
                       std::declval<argparse::Typed<typename N::Options>&>()))>>
    : std::true_type {};

template <typename N, typename = void>
struct has_run : std::false_type {};
template <typename N>
struct has_run<
    N, std::void_t<decltype(N::run(std::declval<const typename N::Options&>(),
                                   std::declval<Env&>()))>>
    : std::is_same<decltype(N::run(std::declval<const typename N::Options&>(),
                                   std::declval<Env&>())),
                   int> {};

template <typename N>
struct CheckNode {
    static_assert(has_meta<N>::value,
                  "cmdtool: every entry needs `static constexpr "
                  "Meta meta{\"name\", \"summary\"};`");
    static_assert(is_group<N>::value || has_options<N>::value,
                  "cmdtool: a command needs `struct Options` "
                  "(default-constructible and copy-assignable)");
    static_assert(is_group<N>::value || has_declare<N>::value,
                  "cmdtool: a command needs `static void "
                  "declare(argparse::Typed<Options> &)`");
    static_assert(is_group<N>::value || has_run<N>::value,
                  "cmdtool: a command needs `static int run(const Options &, "
                  "Env &)` returning int");
    static constexpr bool value = true;
};

// Non-template helpers used by header templates
inline std::string render_help(const argparse::HelpModel& model);
inline int usage_error(Invocation& inv, const std::string& message,
                       const argparse::ArgumentParser& parser);
inline int group_run(Invocation& inv, const TableView& table);
inline int group_help(Invocation& inv, const TableView& table);
inline int group_check(Invocation& inv, const TableView& table);

//---------------------------------------------------------------------
// Leaf / GroupNode adapters and ops_for
//---------------------------------------------------------------------
template <typename C>
struct Leaf {
    using Options = typename C::Options;

    static argparse::Typed<Options> build(Invocation& inv,
                                          GlobalOptions* flags) {
        ++inv.env.stats.leaf_parsers;
        argparse::Typed<Options> cli(inv.path, std::string(C::meta.summary));
        C::declare(cli);
        argparse::ArgumentParser::ArgumentGroup& globals =
            cli.parser().add_argument_group("Global options");
        if (flags != nullptr) {
            flags->declare(globals);
        }
        cli.parser().help_renderer(&render_help);
        return cli;
    }

    static int run(Invocation& inv) {
        std::unique_ptr<GlobalOptions> flags =
            inv.app != nullptr ? inv.app->createGlobalOptions() : nullptr;
        argparse::Typed<Options> cli = build(inv, flags.get());
        const auto parsed = cli.try_parse(inv.args.argc, inv.args.argv);
        if (!parsed) {
            if (parsed.error().code == argparse::ErrorCode::HelpRequested) {
                ++inv.env.stats.help_rendered;
                inv.env.out << cli.format_help();
                return 0;
            }
            return usage_error(inv, parsed.error().message, cli.parser());
        }
        if (flags != nullptr) {
            flags->merge(inv.env);
        }
        ++inv.env.stats.commands_run;
        return C::run(*parsed, inv.env);
    }

    static int help(Invocation& inv) {
        std::unique_ptr<GlobalOptions> flags =
            inv.app != nullptr ? inv.app->createGlobalOptions() : nullptr;
        const argparse::Typed<Options> cli = build(inv, flags.get());
        ++inv.env.stats.help_rendered;
        inv.env.out << cli.format_help();
        return 0;
    }

    static int check(Invocation& inv) {
        try {
            std::unique_ptr<GlobalOptions> flags =
                inv.app != nullptr ? inv.app->createGlobalOptions() : nullptr;
            const argparse::Typed<Options> cli = build(inv, flags.get());
            (void)cli.format_help();
        } catch (const std::exception& error) {
            inv.env.err << "error: command '" << inv.path
                        << "' is declared wrongly: " << error.what() << '\n';
            return 1;
        }
        return 0;
    }
};

template <typename G>
struct GroupNode {
    static int run(Invocation& inv) { return group_run(inv, G::Table::view()); }
    static int help(Invocation& inv) {
        return group_help(inv, G::Table::view());
    }
    static int check(Invocation& inv) {
        return group_check(inv, G::Table::view());
    }
};

template <typename N>
constexpr Ops ops_for() noexcept {
    if constexpr (is_group<N>::value) {
        return Ops{&GroupNode<N>::run, &GroupNode<N>::help,
                   &GroupNode<N>::check};
    } else {
        return Ops{&Leaf<N>::run, &Leaf<N>::help, &Leaf<N>::check};
    }
}

}  // namespace detail

//-------------------------------------------------------------------------
// Group / Registry / Tag
//-------------------------------------------------------------------------

template <typename... Nodes>
struct Registry;

/** @brief Marks a node that has children. */
template <typename... Children>
struct Group {
    static_assert(sizeof...(Children) > 0, "Group needs at least one child");
    static constexpr bool is_group_tag = true;
    using Table = Registry<Children...>;
};

template <typename N>
struct Tag {
    using type = N;
};

/** @brief The compile-time command table. */
template <typename... Nodes>
struct Registry {
    static_assert(sizeof...(Nodes) > 0, "Registry needs at least one command");
    static_assert((detail::CheckNode<Nodes>::value && ...),
                  "cmdtool: invalid command (see the messages above)");

    static constexpr std::size_t size = sizeof...(Nodes);
    static constexpr std::array<Meta, size> metas = {{Nodes::meta...}};
    static constexpr std::size_t name_count =
        (std::size_t{0} + ... + (1 + detail::count_words(Nodes::meta.aliases)));
    static constexpr std::array<NameEntry, name_count> names =
        detail::build_names<name_count>(metas);
    static constexpr std::array<Ops, size> ops = {
        {detail::ops_for<Nodes>()...}};

    static_assert(detail::names_valid(names),
                  "cmdtool: a command name or alias is empty, longer than 32, "
                  "starts with '-', or has a space or control character");
    static_assert(detail::names_unique(names),
                  "cmdtool: two commands (or aliases) in one table have the "
                  "same name");

    static constexpr TableView view() noexcept {
        return TableView{metas.data(), size, names.data(), name_count,
                         ops.data()};
    }
    static constexpr std::size_t find(std::string_view word) noexcept {
        return view().find(word);
    }

    /** @brief Calls f(Tag<Node>{}) for every node, unrolled at compile time. */
    template <typename F>
    static constexpr void for_each(F&& f) {
        (f(Tag<Nodes>{}), ...);
    }
};

//-------------------------------------------------------------------------
// Non-template implementation
//-------------------------------------------------------------------------
namespace detail {

inline std::size_t edit_distance(std::string_view a, std::string_view b) {
    if (a.size() > 32 || b.size() > 32)
        return 99;
    std::size_t row[34];
    for (std::size_t j = 0; j <= b.size(); ++j)
        row[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t diagonal = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t above = row[j];
            const std::size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
            std::size_t best = diagonal + cost;
            if (row[j] + 1 < best)
                best = row[j] + 1;
            if (row[j - 1] + 1 < best)
                best = row[j - 1] + 1;
            row[j] = best;
            diagonal = above;
        }
    }
    return row[b.size()];
}

inline std::string_view suggest(const TableView& table, std::string_view word) {
    const std::size_t limit = word.size() > 6 ? 3 : 2;
    std::string_view best;
    std::size_t best_distance = limit + 1;
    for (std::size_t i = 0; i < table.name_count; ++i) {
        const NameEntry& entry = table.names[i];
        if (table.metas[entry.index].hidden)
            continue;
        std::size_t distance = edit_distance(word, entry.text);
        if (entry.text.substr(0, word.size()) == word && word.size() >= 2) {
            distance = 1;
        }
        if (distance < best_distance) {
            best_distance = distance;
            best = entry.text;
        }
    }
    return best;
}

inline std::string label(const Meta& meta) {
    std::string text(meta.name);
    const std::size_t aliases = count_words(meta.aliases);
    for (std::size_t k = 0; k < aliases; ++k) {
        text += ", ";
        text += std::string(word(meta.aliases, k));
    }
    return text;
}

inline void pad(std::string& text, std::size_t from, std::size_t width) {
    if (text.size() - from < width) {
        text.append(width - (text.size() - from), ' ');
    }
}

inline std::string listing(const TableView& table, bool with_help_row) {
    std::vector<std::string_view> sections;
    std::size_t width = with_help_row ? 4 : 0;
    for (std::size_t i = 0; i < table.size; ++i) {
        if (table.metas[i].hidden)
            continue;
        bool known = false;
        for (const std::string_view section : sections) {
            known = known || section == table.metas[i].section;
        }
        if (!known)
            sections.push_back(table.metas[i].section);
        const std::size_t length = label(table.metas[i]).size();
        width = length > width ? length : width;
    }
    std::string text;
    for (const std::string_view section : sections) {
        text += section.empty() ? std::string("Commands:")
                                : std::string(section) + " commands:";
        text += '\n';
        for (std::size_t i = 0; i < table.size; ++i) {
            if (table.metas[i].hidden || table.metas[i].section != section)
                continue;
            const std::size_t from = text.size();
            text += "  " + label(table.metas[i]);
            pad(text, from, width + 2);
            text += "  " + std::string(table.metas[i].summary) + '\n';
        }
        text += '\n';
    }
    if (with_help_row) {
        text += "Other commands:\n";
        const std::size_t from = text.size();
        text += "  help";
        pad(text, from, width + 2);
        text += "  Print help for a command\n\n";
    }
    return text;
}

inline std::string option_label(const argparse::HelpEntry& entry,
                                bool positional) {
    std::string text = entry.name;
    if (!positional && !entry.metavar.empty()) {
        text += entry.metavar[0] == '{' ? " " + entry.metavar
                                        : " <" + entry.metavar + ">";
    }
    return positional ? "<" + text + ">" : text;
}

inline bool is_help_entry(const argparse::HelpEntry& entry) {
    return entry.name == "-h, --help" || entry.name == "--help-all";
}

inline void append_entries(std::string& text,
                           const std::vector<argparse::HelpEntry>& entries,
                           bool positional) {
    std::size_t width = 0;
    for (const argparse::HelpEntry& entry : entries) {
        if (!is_help_entry(entry) || entry.name == "-h, --help") {
            const std::size_t length = option_label(entry, positional).size();
            width = length > width ? length : width;
        }
    }
    for (const argparse::HelpEntry& entry : entries) {
        if (entry.name == "--help-all")
            continue;
        const std::size_t from = text.size();
        text += "  " + option_label(entry, positional);
        pad(text, from, width + 2);
        text += "  ";
        text += entry.name == "-h, --help" ? std::string("Print help")
                                           : entry.help;
        if (!positional && !entry.metavar.empty() && !entry.defaults.empty()) {
            text += " [default: " + entry.defaults.front() + "]";
        }
        if (!entry.env.empty()) {
            text += " [env: " + entry.env + "]";
        }
        text += '\n';
    }
}

inline std::string usage_line(const argparse::HelpModel& model) {
    std::string text = "Usage: " + model.program;
    std::string operands;
    bool options = false;
    for (const argparse::HelpGroup& group : model.groups) {
        const bool positional = group.title == "positional arguments";
        for (const argparse::HelpEntry& entry : group.entries) {
            if (positional) {
                operands += entry.required ? " <" + entry.name + ">"
                                           : " [" + entry.name + "]";
            } else if (!is_help_entry(entry) || entry.name == "-h, --help") {
                options = true;
            }
        }
    }
    return text + (options ? " [OPTIONS]" : "") + operands;
}

inline std::string render_help(const argparse::HelpModel& model) {
    std::string text;
    if (!model.description.empty()) {
        text += model.description + "\n\n";
    }
    text += usage_line(model) + "\n";
    for (const bool positional : {true, false}) {
        for (const argparse::HelpGroup& group : model.groups) {
            const bool is_positional = group.title == "positional arguments";
            const bool is_options = group.title == "optional arguments";
            if (positional ? !is_positional : !is_options)
                continue;
            if (!group.entries.empty()) {
                text += std::string("\n") +
                        (positional ? "Arguments:" : "Options:") + "\n";
                append_entries(text, group.entries, positional);
            }
        }
    }
    for (const argparse::HelpGroup& group : model.groups) {
        if (group.title != "positional arguments" &&
            group.title != "optional arguments" && !group.entries.empty()) {
            text += "\n" + group.title + ":\n";
            append_entries(text, group.entries, false);
        }
    }
    if (!model.epilog.empty()) {
        text += "\n" + model.epilog + "\n";
    }
    return text;
}

inline int usage_error(Invocation& inv, const std::string& message,
                       const argparse::ArgumentParser& parser) {
    inv.env.err << "error: " << message << "\n\n"
                << usage_line(parser.help_model())
                << "\n\nFor more information, try '" << inv.path
                << " --help'.\n";
    return 2;
}

inline int unknown_command(Env& env, const std::string& path,
                           const TableView& table, std::string_view word) {
    env.err << "error: no such command: `" << word << "`\n";
    const std::string_view guess = word.empty() || word[0] == '-'
                                       ? std::string_view()
                                       : suggest(table, word);
    if (!guess.empty()) {
        env.err << "\n  Did you mean `" << guess << "`?\n";
    }
    env.err << "\nRun `" << path << " --help` for the list of commands.\n";
    return 2;
}

inline int descend(Invocation& inv, const TableView& table, Argv rest,
                   bool help) {
    const std::string_view word = rest.argv[0];
    const std::size_t index = table.find(word);
    if (index == npos) {
        return unknown_command(inv.env, inv.path, table, word);
    }
    Invocation child{inv.env, rest,
                     inv.path + " " + std::string(table.metas[index].name),
                     inv.app};
    return help ? table.ops[index].help(child) : table.ops[index].run(child);
}

inline int group_listing(Invocation& inv, const TableView& table) {
    ++inv.env.stats.help_rendered;
    inv.env.out << "Usage: " << inv.path << " <COMMAND>\n\n"
                << listing(table, false) << "See '" << inv.path
                << " help <command>' for more information on a command.\n";
    return 0;
}

inline int group_run(Invocation& inv, const TableView& table) {
    ++inv.env.stats.groups_entered;
    if (inv.args.argc < 2) {
        inv.env.err << "error: '" << inv.path << "' needs a subcommand\n\n"
                    << listing(table, false);
        return 2;
    }
    const std::string_view word = inv.args.argv[1];
    if (word == "-h" || word == "--help") {
        return group_listing(inv, table);
    }
    if (word == "help") {
        if (inv.args.argc > 2) {
            return descend(inv, table,
                           Argv{inv.args.argc - 2, inv.args.argv + 2}, true);
        }
        return group_listing(inv, table);
    }
    if (!word.empty() && word[0] == '-') {
        inv.env.err << "error: unexpected option `" << word
                    << "` before a subcommand of '" << inv.path
                    << "'\n\nGlobal options go after the command name: "
                    << inv.path << " <COMMAND> " << word << "\n";
        return 2;
    }
    return descend(inv, table, Argv{inv.args.argc - 1, inv.args.argv + 1},
                   false);
}

inline int group_help(Invocation& inv, const TableView& table) {
    if (inv.args.argc > 1) {
        return descend(inv, table, Argv{inv.args.argc - 1, inv.args.argv + 1},
                       true);
    }
    return group_listing(inv, table);
}

inline int group_check(Invocation& inv, const TableView& table) {
    int broken = 0;
    for (std::size_t i = 0; i < table.size; ++i) {
        const std::string name(table.metas[i].name);
        const char* tokens[] = {name.c_str(), nullptr};
        Invocation child{inv.env, Argv{1, tokens}, inv.path + " " + name,
                         inv.app};
        broken += table.ops[i].check(child);
    }
    return broken;
}

inline std::string root_help(const AppInfo& info, const TableView& table,
                             const argparse::ArgumentParser& global) {
    const std::string program(info.name);
    std::string text;
    if (!info.summary.empty()) {
        text += std::string(info.summary) + "\n\n";
    }
    text += "usage: " + program + " [OPTIONS] <COMMAND>\n\n";
    text += listing(table, true);
    const argparse::HelpModel model = global.help_model();
    for (const argparse::HelpGroup& group : model.groups) {
        if (group.title == "optional arguments" && !group.entries.empty()) {
            text += "Options:\n";
            append_entries(text, group.entries, false);
        }
    }
    text += "\nSee '" + program +
            " help <command>' for more information on a specific command.\n";
    return text;
}

inline int help_command(Env& env, const Application* app,
                        const std::string& program, const TableView& table,
                        Argv topic) {
    const std::string_view word = topic.argv[0];
    const std::size_t index = table.find(word);
    if (index == npos) {
        return unknown_command(env, program, table, word);
    }
    Invocation inv{env, topic,
                   program + " " + std::string(table.metas[index].name), app};
    return table.ops[index].help(inv);
}

class NoGlobalOptions final : public GlobalOptions {
   public:
    void declare(argparse::ArgumentParser&) override {}
    void declare(argparse::ArgumentParser::ArgumentGroup&) override {}
    void merge(Env&) override {}
};

}  // namespace detail

inline std::unique_ptr<GlobalOptions> Application::createGlobalOptions() const {
    return std::make_unique<detail::NoGlobalOptions>();
}

inline std::vector<std::string> Application::normalizeArguments(
    int, const char* const*) const {
    return {};
}

inline int Application::run(Env& env, int argc, const char* const* argv) const {
    const std::string program(m_Info.name);

    const std::vector<std::string> normalized =
        normalizeArguments(argc, argv);
    std::vector<const char*> normalized_argv;
    if (!normalized.empty()) {
        normalized_argv.reserve(normalized.size());
        for (const std::string& token : normalized) {
            normalized_argv.push_back(token.c_str());
        }
        argc = static_cast<int>(normalized_argv.size());
        argv = normalized_argv.data();
    }

    const char* const fallback[] = {program.c_str(), nullptr};
    if (argc < 1 || argv == nullptr) {
        argc = 1;
        argv = fallback;
    }

    std::unique_ptr<GlobalOptions> flags = createGlobalOptions();
    bool want_help = false;
    bool want_version = false;
    bool want_list = false;
    std::string command;
    std::vector<std::string> rest;
    argparse::ArgumentParser global(program, std::string(m_Info.summary),
                                    std::string(), false);
    ++env.stats.global_parsers;
    global.posix();
    if (flags != nullptr) {
        flags->declare(global);
    }
    global.add_argument("-h", "--help")
        .action("store_true")
        .bind(want_help)
        .help("Print help");
    global.add_argument("-V", "--version")
        .action("store_true")
        .bind(want_version)
        .help("Print version info and exit");
    global.add_argument("--list")
        .action("store_true")
        .bind(want_list)
        .help("List all commands");
    global.add_argument("command").nargs('?').bind(command).hidden();
    global.add_argument("rest").nargs('*').bind(rest).hidden();

    const argparse::ArgumentParser::ParseResult parsed =
        global.try_parse_args(argc, argv);
    if (!parsed) {
        env.err << "error: " << parsed.message
                << "\n\nFor more information, try '" << program
                << " --help'.\n";
        return 2;
    }
    if (flags != nullptr) {
        flags->merge(env);
    }

    if (want_version) {
        env.out << program << ' ' << m_Info.version << '\n';
        return 0;
    }
    if (want_list) {
        std::size_t width = 0;
        for (std::size_t i = 0; i < m_Table.size; ++i) {
            width =
                !m_Table.metas[i].hidden && m_Table.metas[i].name.size() > width
                    ? m_Table.metas[i].name.size()
                    : width;
        }
        for (std::size_t i = 0; i < m_Table.size; ++i) {
            if (!m_Table.metas[i].hidden) {
                std::string line = "    " + std::string(m_Table.metas[i].name);
                detail::pad(line, 4, width + 2);
                env.out << line << m_Table.metas[i].summary << '\n';
            }
        }
        return 0;
    }
    if (command.empty()) {
        if (want_help) {
            ++env.stats.help_rendered;
            env.out << detail::root_help(m_Info, m_Table, global);
            return 0;
        }
        env.err << "error: a command is required\n\nUsage: " << program
                << " [OPTIONS] <COMMAND>\n\n"
                << "For more information, try '" << program << " --help'.\n";
        return 2;
    }

    const int at = argc - 1 - static_cast<int>(rest.size());
    if (at < 1 || at >= argc || command != argv[at]) {
        env.err << "internal error: cannot locate the command in argv\n";
        return 70;
    }
    const Argv slice{argc - at, argv + at};

    if (command == "help") {
        if (slice.argc == 1) {
            ++env.stats.help_rendered;
            env.out << detail::root_help(m_Info, m_Table, global);
            return 0;
        }
        return detail::help_command(env, this, program, m_Table,
                                    Argv{slice.argc - 1, slice.argv + 1});
    }

    const std::size_t index = m_Table.find(command);
    if (index == npos) {
        int code = 0;
        if (m_Info.external != nullptr && m_Info.external(env, slice, code)) {
            return code;
        }
        return detail::unknown_command(env, program, m_Table, command);
    }

    Invocation inv{env, slice,
                   program + " " + std::string(m_Table.metas[index].name),
                   this};
    try {
        return want_help ? m_Table.ops[index].help(inv)
                         : m_Table.ops[index].run(inv);
    } catch (const std::exception& error) {
        env.err << "error: " << error.what() << '\n';
        return 1;
    }
}

inline int Application::self_check(Env& env) const {
    const std::string program(m_Info.name);
    const char* tokens[] = {program.c_str(), nullptr};
    Invocation root{env, Argv{1, tokens}, program, this};
    return detail::group_check(root, m_Table);
}

}  // namespace cora::driver

#endif  // CORA_DRIVER_ARGPARSE_H
