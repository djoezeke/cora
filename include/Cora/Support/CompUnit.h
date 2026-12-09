#ifndef CORA_SUPPORT_COMPUNIT_H
#define CORA_SUPPORT_COMPUNIT_H

#include <Cora/Support/SourceLocation.h>

#include <cstdint>

namespace cora
{
    class CompUnit
    {
    public:
        struct File
        {
            enum class Status;

            // clang-format off
        struct Stat{};
        struct Path{
            enum class Root{
            cwd,
            fs_root,
            local_cache,
            global_cache,
            lib_dir};

            Root root;
        };
        struct AST{};
        struct Cir{};
        struct Module{};
            // clang-format on

            Status status;
            Stat stat;
            bool is_builtin;
            Path path;
            char *source;
            AST tree;
            Cir *cir;
            Module module;
            bool module_changed;
            Cir *prev_cir;
        };

    private:
        /* data */
    public:
        CompUnit(/* args */);
        ~CompUnit();
    };

} // namespace cora

#endif // CORA_SUPPORT_COMPUNIT_H
