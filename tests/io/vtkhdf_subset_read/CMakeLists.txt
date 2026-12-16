if(CHIPCAE_ENABLE_HDF5)
    chipcae_auto_tests(LIBS chipcae::io LABELS tierA PREFIX vtsr_ TIMEOUT 240)
endif()
