# The Http plugin's server (the /vcam mount); stb_image_write (public domain, third_party/, compiled
# static in Preview.cpp) for the preview's JPEGs.
target_link_libraries(${PLUGIN_TARGET} PUBLIC plugin_Http)
target_include_directories(${PLUGIN_TARGET} SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/third_party")
