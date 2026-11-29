# SITL — виртуальный дирижабль (только хостовая сборка).
add_executable(blimp_sim
    sitl/main.cpp
    physics/physics.cpp
)
target_include_directories(blimp_sim PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(blimp_sim PRIVATE mavlink_c)
target_compile_options(blimp_sim PRIVATE -Wall)
