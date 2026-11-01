idf_component_register(
    SRCS "page_today.c" "page_wx.c" "page_album.c" "ui_util.c"
    INCLUDE_DIRS "include"
    REQUIRES charger gfx todo weather qr
    PRIV_REQUIRES model
)
