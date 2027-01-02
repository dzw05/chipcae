# Relative ratios require optimized library code, comparable to precompiled HDF5.
if(CHIPCAE_ENABLE_HDF5 AND CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo)$")
    chipcae_auto_tests(LIBS chipcae::io LABELS tierA PREFIX iopg_ TIMEOUT 300)
else()
    message(STATUS "iopg_*: not registered (needs HDF5 and a Release/RelWithDebInfo build)")
endif()
