idf_component_register(SRCS Main.cpp REQUIRES persistent_settings fat_filesystem nvs_flash esp_system)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
