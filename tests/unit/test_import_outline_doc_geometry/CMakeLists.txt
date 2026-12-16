if(CHIPCAE_ENABLE_ECAD AND TARGET chipcae-import)
    chipcae_auto_tests(LIBS chipcae::geometry_ecad LABELS tierA TIMEOUT 60 PREFIX import_)
endif()
