#include <iostream>

#include "Server.h"

int main() {
    Server server(8085);

    if (!server.start()) {
        std::cerr << "Failed to start server." << std::endl;
        return 1;
    }

    return 0;
}
