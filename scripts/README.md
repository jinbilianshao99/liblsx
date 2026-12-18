# Linux 构建与 SDK 回归

从项目根目录执行。普通构建只需 CMake、C/C++ 编译器与对应的构建工具；下面的维护脚本另用 Bash、GNU coreutils、tar、diff 和 binutils，不给库本身新增依赖。

```bash
# 快速检查参数、复用构建目录及交付清单；不跑网络测试。
bash scripts/check-build.sh

# 额外构建两种库，校验隔离打包、独立 SDK 消费者和私有符号。
# 只使用本机回环，不跑局域网测试。临时产物用完即删除。
JOBS=2 bash scripts/check-build.sh --sdk

# 需要保留当前主机的 SDK 时，单独打包。
JOBS=2 bash scripts/package-linux.sh
(cd dist && sha256sum -c liblsx-*.tar.gz.sha256)
```

- **指定目标：** `./build_all.sh -p x86,arm64 --strict` 在编译前检查两套工具链。默认仍允许缺少某个已知平台的编译器并跳过该平台；拼错或空平台一律非零退出。这里的 `x86` 沿用项目约定，指本机工具链标签，不能证明产物架构。
- **切换开关：** 同一目录改为 `-DENABLE_TESTS=OFF -DBUILD_EXAMPLES=OFF` 后，项目顶层 `ctest -N` 应为 0。之前的可执行文件可能还在磁盘上，不要用它们作为本轮通过凭证。
- **库边界：** AES、miniz 仅通过公开的 C++ 封装使用。不要引用 SDK 旧版的私有头或未承诺的 C 符号。新的 SDK 将适配说明与 miniz 许可证放在 `share/licenses/lsx/`。安装到新前缀，使用同一版本的头与库重编消费者，避免旧文件残留。
- **交付清单：** `sdk-files.txt` 每行是动作、空格、一个相对路径。所有列出的文件进入隔离构建源目录；`build` 仅编译使用，`copy` 按原路径进入 SDK，`public` 映射到 `include/lsx/`，`notice` 映射到 `share/licenses/lsx/`。归档文件名与清单及少数生成物逐一比对。未列入的本地笔记、日志和临时代码不会被收集。清单只约束文件路径，不验证已列文件的内容；正式打包前仍需复核修改。

新增、改名或删除交付文件时，先把计划交付的文件加入 Git 索引，再生成候选清单并检查差异：

```bash
bash scripts/sdk-manifest.sh > scripts/sdk-files.txt
git diff -- scripts/sdk-files.txt
bash scripts/check-build.sh --sdk
```

清单生成器只供维护者使用。没有 Git 元数据的源码包使用自带清单即可打包，不要在该环境中重新生成清单。新增文件类别、安装规则或第三方源文件时，应同时复核生成规则、归档比对和符号隔离回归。


## 0.9.0 测试与可选工具

运行 `python3 scripts/test-index.py` 可重新生成 `examples/TEST_CASES.md`；Python 只供维护者更新文档，普通构建和测试不需要它。`cmake -P cmake/check-example-index.cmake` 检查演示入口、断言与名称对应关系。新增源码或文档后先暂存待发布文件，再核对 `bash scripts/sdk-manifest.sh` 与 `scripts/sdk-files.txt`；源码包不需要 .git 也可按清单构建。Linux i686 可单独使用 `bash build_all.sh -p i686 --strict`，其编译器前缀用 `I686_TOOLCHAIN_PREFIX` 覆盖。完整编译矩阵请见[平台指南](../example/Platforms/README.md)。
