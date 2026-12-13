# 第一个 liblsx 程序：从配置读取采样率

[main.cpp](main.cpp) 把一段 INI 文本交给 `ConfigStore`，从 `[sensor]` 读取 `sample_rate_hz`。只用内存，不读写配置文件，不需要 Boost、网络或设备。解析失败或读数不等于 1000 时，程序返回非零，Release 构建也会检查。

需要 CMake 3.15+、C++17 编译器和 Make 或 Ninja。用源码构建时还需要 C 编译器。下面的命令从仓库根目录或已解压的 SDK 根目录执行，使用 Linux shell。

## 有源码：直接运行

```sh
cmake -S examples/quickstart -B build/quickstart
cmake --build build/quickstart --config Release --parallel 2
(cd build/quickstart && ctest -C Release -V)
```

看到 `sample_rate_hz=1000` 和测试 `quickstart` 通过即成功。Linux 单配置构建也可直接运行 `./build/quickstart/lsx_quickstart`。

[这个项目的 CMakeLists.txt](CMakeLists.txt) 用 `add_subdirectory` 从本地构建核心库，不需要安装。把示例复制到仓库外时，在配置命令中加 `-DLOCAL_LIBLSX_SOURCE=/绝对路径/liblsx`。

## 已有 SDK：直接链接

在解压后的 SDK 根目录执行以下命令。若 SDK 在其他位置，将 `$PWD` 换成它的安装前缀，即包含 `include` 和 `lib` 的目录。切换接入方式时用不同的构建目录。

```sh
cmake -S examples/quickstart -B build/quickstart-sdk -DLSX_USE_INSTALLED=ON -DCMAKE_PREFIX_PATH="$PWD"
cmake --build build/quickstart-sdk --config Release --parallel 2
(cd build/quickstart-sdk && ctest -C Release -V)
```

要自行生成 SDK，在源码根目录执行下面三条命令，再用上方的 SDK 构建步骤，把前缀改成 `-DCMAKE_PREFIX_PATH="$PWD/build/sdk"`：

```sh
cmake -S . -B build/sdk-build -DCMAKE_BUILD_TYPE=Release -DTARGET_TYPE=static -DENABLE_WEBSOCKET=OFF
cmake --build build/sdk-build --config Release --parallel 2
cmake --install build/sdk-build --config Release --prefix "$PWD/build/sdk"
```

在自己的 CMake 工程中，安装模式只需 `find_package(lsx CONFIG REQUIRED COMPONENTS core)` 和 `target_link_libraries(你的目标 PRIVATE lsx::static)`。仅安装动态库时改用 `lsx::shared`，本示例会自动选择。无需手填头文件路径或链接 Boost。

示例代码不依赖平台 API。以上步骤在 Linux x86_64 验证；Windows、ARM 请使用匹配目标平台的 SDK，交叉编译后在目标机运行程序。
