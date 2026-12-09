#ifndef CORA_SUPPORT_COMPILATION_H
#define CORA_SUPPORT_COMPILATION_H

namespace cora
{
    class Compilation
    {
    private:
    public:
        struct Options
        {
        };

        struct Path
        {
            enum class Root
            {
                global_cache,
                local_cache,
                cora_lib,
            };
        };

    public:
        Compilation(/* args */);
        ~Compilation();

    private:
        Options config;
    };

} // namespace cora

#endif // CORA_SUPPORT_COMPILATION_H
