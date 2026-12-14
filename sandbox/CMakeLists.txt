add_executable(sandbox src/main.cpp)
target_link_libraries(sandbox PRIVATE eng::engine eng::warnings)
set_target_properties(sandbox PROPERTIES ENABLE_EXPORTS ON) # -rdynamic: function names in crash stack traces
