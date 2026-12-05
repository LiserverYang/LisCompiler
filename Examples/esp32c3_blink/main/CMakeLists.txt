idf_component_register(
    SRCS "main.c" "esp_idf_stdio.c"
    PRIV_REQUIRES esp_driver_gpio freertos
    REQUIRED_IDF_TARGETS esp32c3
)

find_program(LISC_EXECUTABLE NAMES lisc lisc.exe REQUIRED)
get_filename_component(lisc_dir "${LISC_EXECUTABLE}" DIRECTORY)
file(GLOB lis_stdlib CONFIGURE_DEPENDS "${lisc_dir}/lstdlib/*.lis")
set(blink_source "${CMAKE_CURRENT_SOURCE_DIR}/blink.lis")
set(blink_object "${CMAKE_CURRENT_BINARY_DIR}/blink_lis.o")

# ESP32-C3 uses the RV32IMC instruction set with the ILP32 ABI.
add_custom_command(
    OUTPUT "${blink_object}"
    COMMAND "${LISC_EXECUTABLE}" "${blink_source}"
        --target riscv32-esp-elf
        --cpu generic-rv32
        --features "+m,+c,+zicsr,+zifencei"
        --allow-ffi
        --out "${blink_object}"
    DEPENDS "${blink_source}" runtime_check.lis "${LISC_EXECUTABLE}" ${lis_stdlib}
    VERBATIM
)
set_source_files_properties("${blink_object}" PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
target_sources(${COMPONENT_LIB} PRIVATE "${blink_object}")
