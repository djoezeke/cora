#include <Cora/Lexer/Lexer.h>

#include <chrono>
#include <cstddef>
#include <iostream>
#include <string_view>

int main()
{
    constexpr std::string_view source =
        "pub func fibonacci(n: u32) -> u32 { "
        "if n < 2 { return n; } "
        "return fibonacci(n - 1) + fibonacci(n - 2); "
        "}";
    constexpr std::size_t iterations = 100000;
    std::size_t token_count = 0;

    const auto start = std::chrono::steady_clock::now();
    for (std::size_t iteration = 0; iteration < iterations; ++iteration)
    {
        token_count += cora::lexer::Lexer(source).lex().size();
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    const auto nanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();

    std::cout << "Lexer: " << iterations << " iterations, " << token_count
              << " tokens, " << nanoseconds << " ns\n";
}
