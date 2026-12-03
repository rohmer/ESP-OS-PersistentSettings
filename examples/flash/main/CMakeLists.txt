idf_component_register(SRCS main.cpp INCLUDE_DIRS "." REQUIRES persistent_settings fat_filesystem log)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
