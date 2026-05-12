#include <iostream>

#include "core/version.h"

int main() {
    std::cout << "nanomatch " << nm::version() << '\n';
    return 0;
}
