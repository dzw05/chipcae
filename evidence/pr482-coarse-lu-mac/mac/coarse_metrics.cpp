// 外部观测工具（仅限 macOS）；不链接进产品，不改产品代码。
// 对应盒子版 coarse-metrics/metrics.cpp（LD_PRELOAD + dlsym(RTLD_NEXT)）：这里改用 dyld 的 __DATA,__interpose
// 机制，经 DYLD_INSERT_LIBRARIES 注入。观测对象、过滤条件和输出字段与盒子版逐项相同：
//   只观测 KSP 选项前缀以 "vem_" 开头且预条件子类型为 LU 的 KSPSetUp（即粗层 LU），
//   输出 n、nnz、factor_nnz、factor_nz_allocated、factor_info_memory、setup_s、rss_before_mib、rss_after_mib、peak_mib。
// 差异（仅为平台适配）：当前驻留内存改用 mach task_info；峰值 RSS 用 getrusage 的 ru_maxrss（macOS 上单位是字节，
// 盒子版 Linux 上是 KiB）。用户自建的未加固二进制不受 SIP 对 DYLD_* 的限制。
#include <petscksp.h>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <string>
#include <sys/resource.h>
#include <mach/mach.h>

static double rss_mib() {
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS)
        return -1.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
}

// 替换函数里直接调用 KSPSetUp：dyld 对注入库自身的引用不做插桩，调用到的是原函数。
static PetscErrorCode observed_KSPSetUp(KSP ksp) {
    const char* destination = std::getenv("PRODUCT_COARSE_METRICS");
    const char* prefix = nullptr;
    PetscCall(KSPGetOptionsPrefix(ksp, &prefix));
    PC pc = nullptr;
    const char* type = nullptr;
    PetscCall(KSPGetPC(ksp, &pc));
    PetscCall(PCGetType(pc, &type));
    const bool observe = destination && prefix && std::string(prefix).starts_with("vem_") && type && std::string(type) == PCLU;
    if (!observe) return KSPSetUp(ksp);
    const double before = rss_mib();
    const auto begin = std::chrono::steady_clock::now();
    const auto code = KSPSetUp(ksp);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    if (code) return code;
    Mat A = nullptr, factor = nullptr;
    PetscCall(KSPGetOperators(ksp, &A, nullptr));
    PetscCall(PCFactorGetMatrix(pc, &factor));
    MatInfo a{}, f{};
    PetscInt n = 0;
    PetscCall(MatGetSize(A, &n, nullptr));
    PetscCall(MatGetInfo(A, MAT_LOCAL, &a));
    PetscCall(MatGetInfo(factor, MAT_LOCAL, &f));
    struct rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    std::ofstream out(destination, std::ios::app);
    out << std::setprecision(17) << "{\"prefix\":\"" << prefix << "\",\"n\":" << n
        << ",\"nnz\":" << a.nz_used << ",\"factor_nnz\":" << f.nz_used
        << ",\"factor_nz_allocated\":" << f.nz_allocated << ",\"factor_info_memory\":" << f.memory
        << ",\"setup_s\":" << seconds << ",\"rss_before_mib\":" << before
        << ",\"rss_after_mib\":" << rss_mib() << ",\"peak_mib\":" << static_cast<double>(usage.ru_maxrss) / (1024.0 * 1024.0) << "}\n";
    return code;
}

#define DYLD_INTERPOSE(replacement, replacee) \
    __attribute__((used)) static struct { const void* replacement_; const void* replacee_; } \
    _interpose_##replacee __attribute__((section("__DATA,__interpose"))) = { \
        reinterpret_cast<const void*>(&replacement), reinterpret_cast<const void*>(&replacee) }
DYLD_INTERPOSE(observed_KSPSetUp, KSPSetUp);
