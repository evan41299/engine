add_library(eng_warnings INTERFACE)
add_library(eng::warnings ALIAS eng_warnings)

target_compile_options(eng_warnings INTERFACE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual>
)

option(ENGINE_WERROR "Treat warnings as errors" OFF)
if(ENGINE_WERROR)
    target_compile_options(eng_warnings INTERFACE $<$<COMPILE_LANGUAGE:CXX>:-Werror>)
endif()
