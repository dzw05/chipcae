#include "identity.hpp"
#include <iostream>
#include <exception>
int main(int argc, char** argv) {
 try { std::cout << chipcae::identity::run({argv+1, argv+argc}) << '\n'; return 0; }
 catch (const std::exception& e) { std::cerr << "missing/invalid identity: " << e.what() << '\n'; return 1; }
}
