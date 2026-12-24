# ViewKiln ESP-IDF Managed Host Runtime (4-Port: Display, Transport, Startup/Partition, Capabilities)
set(VK_HOST_REQUIRES
    viewkiln
    esp_timer
    esp_hw_support
    esp_partition
)
if(NOT DEFINED CONFIG_VK_ENABLE_HMR OR CONFIG_VK_ENABLE_HMR)
    list(APPEND VK_HOST_REQUIRES
        esp_driver_uart
        esp_driver_usb_serial_jtag
    )
endif()

set(VK_HOST_SOURCES "vk_esp32_host.c")
if(CONFIG_VK_SYSTEM_METRICS OR CONFIG_VK_TOUCH_INPUT)
    list(APPEND VK_HOST_SOURCES "vk_esp32_system.c")
endif()

idf_component_register(
    SRCS ${VK_HOST_SOURCES}
    INCLUDE_DIRS "."
    REQUIRES ${VK_HOST_REQUIRES}
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O3)

# Keep Host output off the customer console in transport-free builds.
if(DEFINED CONFIG_VK_ENABLE_HMR AND NOT CONFIG_VK_ENABLE_HMR)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LOG_LOCAL_LEVEL=0)
endif()

# Bind the compiler's arena and layer plan only to a fixed, embedded image.
if(VK_FIXED_IDS)
    if(CONFIG_VK_ENABLE_HMR)
        message(FATAL_ERROR "VK_FIXED_IDS requires CONFIG_VK_ENABLE_HMR=n. Leave VK_FIXED_IDS unset for replaceable applications.")
    endif()
    if(NOT EXISTS "${VK_FIXED_IDS}")
        message(FATAL_ERROR "Missing fixed UI plan: ${VK_FIXED_IDS}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${VK_FIXED_IDS}")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE VK_EMBEDDED_IDS="${VK_FIXED_IDS}")
endif()
