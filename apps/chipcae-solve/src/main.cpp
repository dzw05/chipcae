#include "chipcae/core/error_code.hpp"
#include "chipcae/core/version.hpp"

#ifdef CHIPCAE_SOLVE_BACKEND
#include "fvm_pipeline.hpp"
#include "kokkos_session.hpp"
#endif

#include <iostream>
#include <map>
#include <memory>
#ifdef CHIPCAE_SOLVE_MFEM
#include <mfem.hpp>
#endif
#include <string>
#ifdef CHIPCAE_ENABLE_MPI
#include <mpi.h>
#endif
#ifdef CHIPCAE_SOLVE_INPUTS
#include "chipcae/solve/case_loader.hpp"
#endif
namespace {
struct MpiSession {
    int rank = 0, size = 1;
    MpiSession(int& argc, char**& argv) {
#ifdef CHIPCAE_ENABLE_MPI
        MPI_Init(&argc, &argv);
        MPI_Comm_rank(MPI_COMM_WORLD, &rank);
        MPI_Comm_size(MPI_COMM_WORLD, &size);
#else
        (void)argc;
        (void)argv;
#endif
    }
    ~MpiSession() {
#ifdef CHIPCAE_ENABLE_MPI
        MPI_Finalize();
#endif
    }
};
} // namespace
int main(int argc, char** argv) {
    MpiSession mpi(argc, argv);
    auto fail = [&](int code, const std::string& message) {
        if (mpi.rank == 0) {
            std::cerr << "chipcae-solve: " << message << '\n';
            std::cerr.flush();
        }
        return code;
    };
    if (argc == 2 && std::string(argv[1]) == "--help") {
        if (mpi.rank == 0)
            std::cout << "Usage: chipcae-solve --case <case.json> --profile <run_profile.json> "
                         "--out <run_dir> [--cut-output hex]\n";
        return 0;
    }
    if (argc == 2 && std::string(argv[1]) == "--version") {
        if (mpi.rank == 0)
            std::cout << "chipcae-solve " << chipcae::version_string() << '\n';
        return 0;
    }
    std::map<std::string, std::string> args;
    for (int i = 1; i < argc; i += 2) {
        std::string key = argv[i];
        if ((key != "--case" && key != "--profile" && key != "--out" && key != "--cut-output") ||
            i + 1 == argc || args.contains(key) || std::string(argv[i + 1]).starts_with("--") ||
            std::string(argv[i + 1]).empty())
            return fail(chipcae::ErrorCode::INPUT_INVALID,
                        "expected exactly --case <path> --profile <path> --out <path>");
        args.emplace(key, argv[i + 1]);
    }
    if (!args.contains("--case") || !args.contains("--profile") || !args.contains("--out") ||
        (args.contains("--cut-output") && args.at("--cut-output") != "hex"))
        return fail(chipcae::ErrorCode::INPUT_INVALID,
                    "expected exactly --case <path> --profile <path> --out <path>");
#ifdef CHIPCAE_SOLVE_INPUTS
    auto exception_exit = [&](int code, const std::string& message) {
        fail(code, message);
#ifdef CHIPCAE_ENABLE_MPI
        int initialized = 0;
        MPI_Initialized(&initialized);
        if (initialized) {
            int finalized = 0;
            MPI_Finalized(&finalized);
            if (!finalized && mpi.size > 1)
                MPI_Abort(MPI_COMM_WORLD, code);
        }
#endif
        return code;
    };
    try {
        auto inputs =
            chipcae::solve::load_inputs(args.at("--case"), args.at("--profile"), mpi.size);
#if !defined(MFEM_USE_CUDA) || !defined(CHIPCAE_SOLVE_MFEM)
        if (inputs.backend == "cuda")
            return fail(chipcae::ErrorCode::NOT_IMPLEMENTED,
                        "chipcae-solve built without CUDA-enabled MFEM");
#endif
#ifdef CHIPCAE_SOLVE_BACKEND
        chipcae::solve::detail::PetscRuntime petsc([](PetscErrorCode code) {
            if (code)
                throw chipcae::solve::InputError(chipcae::ErrorCode::INTERNAL,
                                                 "PETSc error " + std::to_string(code));
        });
        chipcae::solve::detail::KokkosSession kokkos;
#endif
#if defined(MFEM_USE_CUDA) && defined(CHIPCAE_SOLVE_MFEM)
#if defined(CHIPCAE_CI_INJECT_CUDA_FAULT) && defined(MFEM_USE_CUDA)
#error "injected CUDA-branch compile fault (CI self-test)"
#endif
        // MFEM device state is process-global; keep it alive through solve::run below.
        // Device selection alone does not guarantee CUDA support in downstream solver operators.
        std::unique_ptr<mfem::Device> device;
        if (inputs.backend == "cuda") {
            device = std::make_unique<mfem::Device>("cuda");
            if (mpi.rank == 0)
                device->Print(std::cout);
        }
#endif
#ifdef CHIPCAE_SOLVE_BACKEND
        inputs.cut_as_hex = args.contains("--cut-output");
        return inputs.family == "fvm" ? chipcae::solve::run_fvm(inputs, args.at("--out"))
                                      : chipcae::solve::run(inputs, args.at("--out"));
#else
        (void)inputs;
#endif
    } catch (const chipcae::solve::InputError& error) {
        return exception_exit(error.code, error.what());
    } catch (const std::exception& error) {
        return exception_exit(chipcae::ErrorCode::INTERNAL, error.what());
    }
#endif
    return fail(chipcae::ErrorCode::NOT_IMPLEMENTED,
                "numerical backend unavailable: enable JSONcons/MPI/HDF5 and PETSc-enabled MFEM");
}
