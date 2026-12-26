#include "identity.hpp"

#include <jsoncons/json.hpp>
#include <sys/file.h>
#if defined(__APPLE__)
#include <stdlib.h>
#else
#include <sys/random.h>
#endif
#include <array>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <map>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace chipcae::identity {
namespace {
using J = jsoncons::json;
[[noreturn]] void fail() {
    throw std::runtime_error("missing or invalid project identity records");
}
struct Fd {
    int n;
    explicit Fd(int value) : n(value) {
        if (n < 0)
            fail();
    }
    ~Fd() { close(n); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
};
void sync(int fd) {
    if (fsync(fd) != 0)
        fail();
}
Fd dir(int parent, const std::string& name) {
    return Fd(openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
}
void mkdir_checked(int parent, const char* name, bool exclusive) {
    if (mkdirat(parent, name, 0700) != 0 && (errno != EEXIST || exclusive))
        fail();
    auto check = dir(parent, name);
    sync(parent);
}
bool uuid(const std::string& s) {
    if (s.size() != 36 || s[14] != '4' || std::string("89ab").find(s[19]) == std::string::npos)
        return false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-')
                return false;
        } else if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
            return false;
    }
    return true;
}
std::string allocate() {
    std::array<unsigned char, 16> b{};

#if defined(__APPLE__)
    arc4random_buf(b.data(), b.size());
#else
    size_t used = 0;
    while (used < b.size()) {
        auto n = getrandom(b.data() + used, b.size() - used, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            fail();
        used += static_cast<size_t>(n);
    }
#endif
    b[6] = (b[6] & 15) | 64;
    b[8] = (b[8] & 63) | 128;
    const char* hex = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < b.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            s += '-';
        s += hex[b[i] >> 4];
        s += hex[b[i] & 15];
    }
    return s;
}
bool hash(const std::string& s) {
    if (s.size() != 64)
        return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    return true;
}
std::string field(const J& j, const char* key) {
    if (!j.is_object() || !j.contains(key) || !j.at(key).is_string())
        fail();
    return j.at(key).as<std::string>();
}
J read(int parent, const std::string& name) {
    Fd fd(openat(parent, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    struct stat st{};
    if (fstat(fd.n, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size < 1 ||
        st.st_size > 1024 * 1024)
        fail();
    std::string text;
    std::array<char, 4096> buf{};
    for (;;) {
        auto n = ::read(fd.n, buf.data(), buf.size());
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            fail();
        if (n == 0)
            break;
        text.append(buf.data(), static_cast<size_t>(n));
        if (text.size() > 1024 * 1024)
            fail();
    }
    return J::parse(text);
}
void install(int parent, const std::string& name, const J& value) {
    const std::string temp = ".tmp-" + allocate();
    Fd fd(openat(parent, temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    try {
        const auto bytes = value.to_string();
        size_t offset = 0;
        while (offset < bytes.size()) {
            auto n = write(fd.n, bytes.data() + offset, bytes.size() - offset);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                fail();
            offset += static_cast<size_t>(n);
        }
        sync(fd.n);
        if (linkat(parent, temp.c_str(), parent, name.c_str(), 0) != 0)
            fail();
        if (unlinkat(parent, temp.c_str(), 0) != 0)
            fail();
        sync(parent);
    } catch (...) {
        unlinkat(parent, temp.c_str(), 0);
        throw;
    }
}
std::map<std::string, J> records(int fd, const char* key, size_t fields) {
    std::map<std::string, J> result;
    DIR* d = fdopendir(dup(fd));
    if (!d)
        fail();
    try {
        for (;;) {
            errno = 0;
            auto* e = readdir(d);
            if (!e) {
                if (errno)
                    fail();
                break;
            }
            const std::string name = e->d_name;
            if (name == "." || name == "..")
                continue;
            if (name.size() != 41 || name.substr(36) != ".json" || !uuid(name.substr(0, 36)))
                fail();
            J j = read(fd, name);
            if (!j.is_object() || j.size() != fields || field(j, key) != name.substr(0, 36))
                fail();
            result.emplace(name.substr(0, 36), std::move(j));
        }
        closedir(d);
    } catch (...) {
        closedir(d);
        throw;
    }
    return result;
}
// Candidate semantics only: preserve the four supplied entries, never infer equivalence.
void business_key(const J& key, const std::string& project) {
    if (!key.is_object() || key.size() != 4 || field(key, "project_id") != project)
        fail();
    if (field(key, "analysis_type").empty() || field(key, "research_purpose").empty())
        fail();
    if (!key.contains("comparison_framework") || !key.at("comparison_framework").is_object())
        fail();
    const auto& framework = key.at("comparison_framework");
    if (framework.size() != 4)
        fail();
    for (const auto* k : {"bc", "materials", "mesh", "monitors"})
        if (!hash(field(framework, k)))
            fail();
}
struct Store {
    Fd root, tasks, designs, allocations, task_seals, design_seals;
    J project;
    std::string pid;
    std::map<std::string, J> ts, ds;
    explicit Store(int parent)
        : root(dir(parent, "identity")), tasks(dir(root.n, "tasks")),
          designs(dir(root.n, "designs")), allocations(dir(root.n, "allocations")),
          task_seals(dir(allocations.n, "tasks")), design_seals(dir(allocations.n, "designs")),
          project(read(root.n, "project.json")), pid(field(project, "project_id")),
          ts(records(tasks.n, "task_id", 4)), ds(records(designs.n, "design_id", 5)) {
        if (!project.is_object() || project.size() != 1 || !uuid(pid))
            fail();
        if (read(allocations.n, "project.json") != project ||
            records(task_seals.n, "task_id", 4) != ts ||
            records(design_seals.n, "design_id", 5) != ds)
            fail();
        for (const auto& [id, t] : ts) {
            (void)id;
            if (field(t, "project_id") != pid || field(t, "business_key_status") != "待确认")
                fail();
            business_key(t.at("business_key"), pid);
        }
        for (const auto& [id, d] : ds) {
            if (field(d, "project_id") != pid || !ts.contains(field(d, "task_id")) ||
                !hash(field(d, "source_hash")) || !d.contains("design_parent_id"))
                fail();
            if (!d.at("design_parent_id").is_null()) {
                auto p = field(d, "design_parent_id");
                if (!uuid(p) || p == id || !ds.contains(p) ||
                    field(ds.at(p), "task_id") != field(d, "task_id"))
                    fail();
                // Reject cycles even when all referenced files individually parse.
                size_t steps = 0;
                auto current = p;
                while (!ds.at(current).at("design_parent_id").is_null()) {
                    if (++steps > ds.size())
                        fail();
                    current = field(ds.at(current), "design_parent_id");
                    if (!ds.contains(current))
                        fail();
                }
            }
        }
    }
};
} // namespace
std::string run(const std::vector<std::string>& a) {
    if (a.size() < 2)
        fail();
    const auto& cmd = a[0];
    Fd project(open(a[1].c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (cmd == "init") {
        if (a.size() != 2)
            fail();
        mkdir_checked(project.n, ".chipcae", true);
    }
    auto chip = dir(project.n, ".chipcae");
    if (flock(chip.n, LOCK_EX) != 0)
        fail();
    if (cmd == "init") {
        mkdir_checked(chip.n, "identity", true);
        auto root = dir(chip.n, "identity");
        mkdir_checked(root.n, "tasks", true);
        mkdir_checked(root.n, "designs", true);
        mkdir_checked(root.n, "allocations", true);
        auto allocations = dir(root.n, "allocations");
        mkdir_checked(allocations.n, "tasks", true);
        mkdir_checked(allocations.n, "designs", true);
        J p;
        p["project_id"] = allocate();
        install(allocations.n, "project.json", p);
        install(root.n, "project.json", p);
    }
    Store s(chip.n);
    if (cmd == "init")
        return s.project.to_string();
    if (cmd == "show") {
        if (a.size() == 2)
            return s.project.to_string();
        if (a.size() != 4 || !uuid(a[2]) || !uuid(a[3]) || !s.ts.contains(a[2]) ||
            !s.ds.contains(a[3]) || field(s.ds.at(a[3]), "task_id") != a[2])
            fail();
        return s.ds.at(a[3]).to_string();
    }
    if (cmd == "new-task") {
        if (a.size() != 3)
            fail();
        J key = J::parse(a[2]);
        business_key(key, s.pid);
        const auto id = allocate();
        J t;
        t["task_id"] = id;
        t["project_id"] = s.pid;
        t["business_key"] = key;
        t["business_key_status"] = "待确认";
        install(s.task_seals.n, id + ".json", t);
        install(s.tasks.n, id + ".json", t);
        return read(s.tasks.n, id + ".json").to_string();
    }
    if (cmd == "new-design") {
        if ((a.size() != 4 && a.size() != 5) || !uuid(a[2]) || !s.ts.contains(a[2]) || !hash(a[3]))
            fail();
        J parent = J::null();
        if (a.size() == 5) {
            if (!uuid(a[4]) || !s.ds.contains(a[4]) || field(s.ds.at(a[4]), "task_id") != a[2])
                fail();
            parent = a[4];
        }
        for (const auto& [id, d] : s.ds) {
            (void)id;
            if (field(d, "task_id") == a[2] && field(d, "source_hash") == a[3] &&
                d.at("design_parent_id") == parent)
                fail();
        }
        const auto id = allocate();
        J d;
        d["project_id"] = s.pid;
        d["task_id"] = a[2];
        d["design_id"] = id;
        d["source_hash"] = a[3];
        d["design_parent_id"] = parent;
        install(s.design_seals.n, id + ".json", d);
        install(s.designs.n, id + ".json", d);
        return read(s.designs.n, id + ".json").to_string();
    }
    fail();
}
} // namespace chipcae::identity
