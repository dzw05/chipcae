if(CHIPCAE_ENABLE_HDF5)
    chipcae_auto_tests(LIBS chipcae::io LABELS tierA PREFIX iorca_ TIMEOUT 600)
endif()
