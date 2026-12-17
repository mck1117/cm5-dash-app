# Upstream's code as it is: not built with the project's -Werror warning set (the `common` target)
add_library(qrcodegen STATIC qrcodegen.cpp)
target_include_directories(qrcodegen SYSTEM PUBLIC .)
target_compile_features(qrcodegen PUBLIC cxx_std_11)
