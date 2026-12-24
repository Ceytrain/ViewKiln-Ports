# ViewKiln aligned VKP1 bundle embedding helper for ESP-IDF.
# ESP-IDF's built-in EMBED_FILES places binary blobs in `.rodata.embedded` without
# `.balign 4`, which can violate VKU1/VKP1's 4-byte alignment requirement.
# Usage in main/CMakeLists.txt:
#   include(vk_embed_vkp)
#   vk_embed_vkp(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../../dist-vk/app.vkp" app_vkp)
# Exposes symbols: `_binary_<symbol_prefix>_start` and `_binary_<symbol_prefix>_end`.
function(vk_embed_vkp target vkp_file symbol_prefix)
    get_filename_component(vkp_abs "${vkp_file}" ABSOLUTE)
    get_filename_component(vkp_dir "${vkp_abs}" DIRECTORY)
    get_filename_component(vkp_name "${vkp_abs}" NAME)
    set(asm_out "${CMAKE_CURRENT_BINARY_DIR}/${symbol_prefix}_aligned.S")
    file(WRITE "${asm_out}"
".section .rodata\n"
".balign 4\n"
".global _binary_${symbol_prefix}_start\n"
"_binary_${symbol_prefix}_start:\n"
".incbin \"${vkp_name}\"\n"
".global _binary_${symbol_prefix}_end\n"
"_binary_${symbol_prefix}_end:\n")
    set_source_files_properties("${asm_out}" PROPERTIES
        OBJECT_DEPENDS "${vkp_abs}"
        COMPILE_OPTIONS "-Wa,-I${vkp_dir}")
    target_sources(${target} PRIVATE "${asm_out}")
endfunction()
