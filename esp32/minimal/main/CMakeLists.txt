get_filename_component(ui "${VK_FIXED_IDS}" DIRECTORY)
idf_component_register(SRCS "main.c" INCLUDE_DIRS "${ui}" REQUIRES vk_esp32_host)
