#include "adapter.hpp"
#include "verified_submission_v1.hpp"

#include <iostream>
#include <optional>
#define main unused_product_main
#include SCREEN_READER_SOURCE
#undef main
using namespace chipcae::screen;
int main(int argc, char** argv) try {
    const std::string mode = argc == 2 ? argv[1] : "";
    test::Factory f;
    f.root = std::filesystem::temp_directory_path() / chipcae::jobmgr::make_run_id();
    f.controls["signed_fixture"] = "independent-test-double";
    auto adapters = f.adapters();
    bool launched = false;
    int authority_copy = -1;
    std::optional<verified_submission_v1::VerifiedSubmission> received;
    const auto raw =
        test::bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "native-three-cell.input.native");
    adapters.launch_verified = [&](int fd, int authority) -> long {
        if (mode == "kind_tampered") {
            std::string material;
            char block[4096];
            for (ssize_t n; (n = read(fd, block, sizeof(block))) > 0;)
                material.append(block, static_cast<std::size_t>(n));
            auto forged = parse_strict(material);
            forged["native_input_kind"] = "canonical_case_json_legacy";
            forged["native_bytes"] = raw;
            material = canonical(forged);
            if (ftruncate(fd, 0) || lseek(fd, 0, SEEK_SET) < 0 ||
                write(fd, material.data(), material.size()) !=
                    static_cast<ssize_t>(material.size()) ||
                lseek(fd, 0, SEEK_SET) < 0)
                throw std::runtime_error("test material write");
            try {
                (void)verified_submission_v1::receive(fd, authority);
            } catch (const Rejection&) {
                launched = true;
                return getpid();
            }
            throw std::runtime_error("forged kind accepted");
        }
        auto h = verified_submission_v1::receive(fd, authority);
        if (mode == "missing") {
            if (text(h.fields(), "native_input_kind") != "canonical_case_json_legacy" ||
                h.native_bytes() !=
                    canonical(canonical_case(parse_strict(
                        test::bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "case-v3.json")))))
                throw std::runtime_error("legacy kind or bytes mismatch");
            try {
                (void)verified_submission_v1::require_native_input(h);
            } catch (const Rejection&) {
                launched = true;
                return getpid();
            }
            throw std::runtime_error("legacy native consumption accepted");
        }
        if (text(h.fields(), "native_input_kind") != "input.native")
            throw std::runtime_error("native kind missing");
        if (h.native_bytes() != raw ||
            text(h.fields(), "native_input_sha256") != chipcae::jobmgr::sha256_hex(raw))
            throw std::runtime_error("native identity mismatch");
        Reader reader(verified_submission_v1::require_native_input(h));
        auto frame = grid(reader, 1000000);
        auto model = problem(reader, frame, 1000000);
        if ((frame.size[0] != 3 || frame.size[1] != 1 || frame.size[2] != 1) ||
            frame.dies.size() != 2 || !frame.dies.contains("A") || !frame.dies.contains("B") ||
            model.sources.size() != 1)
            throw std::runtime_error("Reader fields mismatch");
        authority_copy = dup(authority);
        received = std::move(h);
        launched = true;
        return getpid();
    };
    Ledger ledger(f.root, adapters);
    auto c = f.vectors.at("submit_without_case");
    c["case"] =
        parse_strict(test::bytes(std::filesystem::path(SCREEN_FIXTURE_DIR) / "case-v3.json"));
    c = parse_strict(f.prepare(c.to_string(), ledger));
    if (mode == "oversize") {
        bool rejected = false;
        try {
            check_native_size(512ULL * 1024 * 1024 + 1);
        } catch (const Rejection&) {
            rejected = true;
        }
        if (!rejected)
            throw std::runtime_error("size accepted");
    } else if (mode == "legacy_hash") {
        if (input_identity(c.at("case")).at("input_hash") !=
            Json("6fc9816d3f0f12e393dadac3295f09d575149585f2e522d78309bcd67993aa23"))
            throw std::runtime_error("legacy hash changed");
    } else {
        if (mode != "missing") {
            std::string hex;
            for (unsigned char b : raw) {
                hex += "0123456789abcdef"[b >> 4];
                hex += "0123456789abcdef"[b & 15];
            }
            c["input.native"] = Json::object();
            c["input.native"]["encoding"] = "hex";
            c["input.native"]["bytes"] = hex;
            Json files = Json::array();
            Json entry = Json::object();
            entry["name"] = "input.native";
            entry["sha256"] = chipcae::jobmgr::sha256_hex(raw);
            files.push_back(entry);
            c["input_hash"] = input_identity(c.at("case"), files).at("input_hash");
            if (mode == "byte_flip")
                c["input.native"]["bytes"] = "00" + hex.substr(2);
        }
        auto p = c;
        p["op"] = "preview";
        p["request_id"] = "native-preview";
        p.erase("preview_sha256");
        const auto plan = ledger.handle(p.to_string());
        Json reply = plan;
        if (plan.contains("preview_sha256")) {
            c["preview_sha256"] = plan.at("preview_sha256");
            reply = ledger.handle(c.to_string());
        }
        if (mode == "byte_flip" &&
            (text(reply, "field") != "/input_hash" || text(reply, "code") != "INTEGRITY_FAILED"))
            throw std::runtime_error("wrong byte flip rejection: " + reply.to_string());
        if ((mode == "reader_ok" || mode == "missing" || mode == "kind_tampered")
                ? !launched || text(reply, "status") != "accepted"
                : text(reply, "status") != "rejected")
            throw std::runtime_error(reply.to_string());
    }
    if (received) {
        verified_submission_v1::authorize_start(*received, authority_copy);
        const auto attempt = ledger.observe().at("attempt");
        if (test::bytes(f.root / text(attempt, "native_input_ref")) != raw ||
            text(attempt, "native_input_sha256") != chipcae::jobmgr::sha256_hex(raw))
            throw std::runtime_error("installed Store bytes mismatch");
        close(authority_copy);
    }
    std::filesystem::remove_all(f.root);
    std::cout << mode << " passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
