#include "sha256_stream.hpp"

#include <chipcae/jobmgr/local_paths.hpp>
#include <iostream>
#include <string_view>
int main() {
    for (const auto& [input, expected] :
         {std::pair<std::string_view, std::string_view>{
              "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
          {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}}) {
        chipcae::jobmgr::detail::Sha256 hash;
        for (char c : input)
            hash.update(&c, 1);
        if (hash.hex_final() != expected || chipcae::jobmgr::sha256_hex(input) != expected)
            return 1;
    }
    std::cout << "SHA-256: 2 known vectors passed (streaming and one-shot)\n";
}
