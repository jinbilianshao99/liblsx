# LIBLSX 0.10.1 验证记录

基线为 [v0.10.0](https://github.com/jinbilianshao99/liblsx/tree/v0.10.0)。两套本机构建均启用 `ENABLE_TESTS=ON` 和 `BUILD_EXAMPLES=ON`，编译静态库和动态库。CTest 会将多个断言合并为一个测试项，其数量与直接运行 `lsx_tests` 不同。

| Release 环境 | lsx_tests 通过 / 失败 / 跳过 | CTest 通过 / 失败 / 跳过 | 其中示例 |
|---|---|---|---|
| WSL Ubuntu 24.04 x86_64，GCC 13.3 | 530 / 0 / 2 | 70 / 0 / 2 | 20 / 20 |
| Windows x64，Visual Studio 2022，MSVC 19.38 | 464 / 0 / 8 | 43 / 0 / 7 | 18 / 18 |

两个平台均跳过需要单独启用的局域网广播和组播。Windows 还跳过 Linux 文件描述符限制、四项 Linux 伪终端和一项 POSIX 长文件名测试。最后一项位于合并的 CTest 测试中。

## 回归场景

- 日志备份目标为目录时保留旧日志，移除阻碍后下一次轮转成功。独占文件能增减行数上限，共享冲突后仍能写入。
- Linux 进程只剩一个可用文件描述符时拒绝创建无法唤醒的 TCP 监听端和 UDP 会话。恢复资源后同一对象可以重试。
- 在另一个线程持有发送锁时修改超时，检查保存值和会话值均不变。另用 Linux 回环套接字复现，原 2000 ms 的超时在设置 40 ms 失败后仍然生效。
- 在线程池关闭后从新线程调用 `waitIdle()`，并验证仅可移动任务和参数。MSVC 构建未注入额外的 `/DNOMINMAX` 环境参数。

## SDK

Linux 使用 GCC 13，Windows 使用 LLVM-MinGW 20261215 UCRT。八套 SDK 均验证已安装 CMake 包的静态与动态链接，动态库未导出 `lsx_private_` 符号，Linux SONAME 均为 `liblsx.so.4`。Windows MSVC 的本地构建仅用于源码验证，未作为预编译包发布。

Linux 和 Windows 的 i686、x86_64 静态与动态示例均运行并输出 `sample_rate_hz=1000`。Linux i686 使用对应的 32 位加载器运行。ARM 目标完成交叉编译和链接，未在目标板运行。未测试真实串口、GPIO、I²C 或 SPI 设备。
