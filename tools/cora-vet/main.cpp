#include <Cora/Driver/Driver.h>

#include <iostream>
#include <vector>

int main(int argc, char **argv)
{
    std::vector<const char *> arguments{"cora", "vet"};
    for (int index = 1; index < argc; ++index)
        arguments.push_back(argv[index]);
    return cora::driver::Driver{}.run(
        static_cast<int>(arguments.size()), arguments.data(), std::cout,
        std::cerr);
}
