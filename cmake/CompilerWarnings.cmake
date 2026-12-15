add_library(eng_warnings INTERFACE)
add_library(eng::warnings ALIAS eng_warnings)

if(MSVC) # cl and clang-cl
    # /W4 + the GCC-set equivalents: 4265 non-virtual dtor, 4456-4459 shadowing.
    target_compile_options(eng_warnings INTERFACE $<$<COMPILE_LANGUAGE:CXX>:/W4 /permissive- /w14265 /w14456 /w14457 /w14458 /w14459>)
else()
    target_compile_options(eng_warnings INTERFACE
        $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual>
    )
endif()

option(ENGINE_WERROR "Treat warnings as errors" OFF)
if(ENGINE_WERROR)
    target_compile_options(eng_warnings INTERFACE $<$<COMPILE_LANGUAGE:CXX>:$<IF:$<BOOL:${MSVC}>,/WX,-Werror>>)
endif()
