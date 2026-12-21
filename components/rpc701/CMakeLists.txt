idf_component_register(
    SRCS
        "src/port_esp_os.c"
        "src/rpc_701.c"
        "src/rpc_evt.c"
        "src/rpc_req.c"
        "src/rpc_rsp.c"
        "src/rpc_slave_if.c"
        "src/rpc_transfer.c"
        "src/rpc_wrap.c"
        "protobuf-c/protobuf-c.c"
        "protobuf/rpc_messages.pb-c.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES esp_event
    PRIV_REQUIRES esp_ringbuf esp_timer
)
