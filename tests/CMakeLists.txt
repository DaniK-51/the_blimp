include(CTest)

function(add_blimp_test name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE blimp_core)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(${name} PRIVATE -Wall)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

add_blimp_test(test_esp_link)
add_blimp_test(test_mixer)
add_blimp_test(test_failsafe)
