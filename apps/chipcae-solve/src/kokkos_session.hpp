#pragma once

#ifdef CHIPCAE_ENABLE_KOKKOS
#include <Kokkos_Core.hpp>
#include <optional>
#include <stdexcept>
#endif
#ifdef CHIPCAE_FVM_THERMAL
#include <petscsys.h>
#endif

namespace chipcae::solve::detail {

// ScopeGuard itself cannot borrow a host runtime, or restart a finalized one.
class KokkosSession {
public:
    KokkosSession(const KokkosSession&) = delete;
    KokkosSession& operator=(const KokkosSession&) = delete;
    KokkosSession(KokkosSession&&) = delete;
    KokkosSession& operator=(KokkosSession&&) = delete;

#ifdef CHIPCAE_ENABLE_KOKKOS
    KokkosSession() {
        if (needs_init())
            guard_.emplace();
    }
    KokkosSession(int& argc, char**& argv) {
        if (needs_init())
            guard_.emplace(argc, argv);
    }

private:
    static bool needs_init() {
        if (Kokkos::is_finalized())
            throw std::runtime_error("Kokkos has already been finalized");
        return !Kokkos::is_initialized();
    }
    std::optional<Kokkos::ScopeGuard> guard_;
#else
    KokkosSession() {}
    KokkosSession(int&, char**&) {}
#endif
};

#ifdef CHIPCAE_FVM_THERMAL
// Construct this before KokkosSession. Separate RAII objects also release PETSc
// if starting Kokkos throws, and keep the caller's PETSc error translation.
class PetscRuntime {
public:
    explicit PetscRuntime(void (*check)(PetscErrorCode),
                          int* argc = nullptr,
                          char*** argv = nullptr) {
        PetscBool initialized = PETSC_FALSE;
        check(PetscInitialized(&initialized));
        if (!initialized) {
            check(argc ? PetscInitialize(argc, argv, nullptr, nullptr)
                       : PetscInitializeNoArguments());
            owned_ = true;
        }
    }
    ~PetscRuntime() {
        if (owned_)
            PetscFinalize();
    }
    PetscRuntime(const PetscRuntime&) = delete;
    PetscRuntime& operator=(const PetscRuntime&) = delete;

private:
    bool owned_ = false;
};
#endif

} // namespace chipcae::solve::detail
