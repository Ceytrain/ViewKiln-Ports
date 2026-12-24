idf_component_register(SRCS "main.c" INCLUDE_DIRS "." REQUIRES vk_esp32_host waveshare_43
    EMBED_FILES "../ui/dist/monitor.vkp")
if(NOT CONFIG_VK_ENABLE_HMR)
    idf_component_get_property(host_lib vk_esp32_host COMPONENT_LIB)
    target_compile_definitions(${host_lib} PRIVATE
        VK_EMBEDDED_IDS="${CMAKE_CURRENT_LIST_DIR}/../ui/dist/monitor_ids.h")
endif()
