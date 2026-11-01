idf_component_register(
    SRCS "todo.c" "todo_nvs.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES nvs_flash
)
