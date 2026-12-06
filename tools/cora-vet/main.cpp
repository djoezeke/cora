#include <cora/vet/Vet.h>

#include <iostream>

int main(int argc, char **argv)
{
    return cora::tooling::vet::run(argc, argv, std::cout, std::cerr);
}
