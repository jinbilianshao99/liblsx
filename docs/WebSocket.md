# WebSocket（DataTransfer 可选功能）

WebSocket 已并入 DataTransfer。请阅读 [DataTransfer 使用说明](../example/DataTransfer/LIBLSX%20%E5%B7%A5%E5%85%B7%E5%BA%93%20DataTransfer%20%E6%A8%A1%E5%9D%97%20%E4%BD%BF%E7%94%A8%E8%AF%B4%E6%98%8E%E6%96%87%E6%A1%A3.md#websocket可选)。

- 新头文件：`DataTransfer/WebSocket.h`。旧 `WebSocket/WebSocket.h` 为兼容入口。
- 启用构建：`-DENABLE_WEBSOCKET=ON`；链接独立的 `liblsx_websocket`。
- [回显示例](../examples/example_websocket.cpp) · [专项测试](../tests/test_websocket.cpp)
