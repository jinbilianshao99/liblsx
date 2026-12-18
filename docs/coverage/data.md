# 数据、配置、协议和日志：功能验收清单

这里的“覆盖”是给每个公开功能组列出可运行样例和可定位的断言，不是行覆盖率、分支覆盖率或所有输入组合的证明。每组先运行 `example_*`，再用 `lsx_tests` 跑相应的测试文件。示例包含实际检查，不依赖 Release 模式下会消失的 `assert`。

## 在 Linux x86 复现

从仓库根目录执行。若已按[总清单](README.md)构建，可直接进入相同的构建目录运行后四条命令。本组不依赖 WebSocket、外部服务或开发板。

```sh
cmake -S . -B build/data -DCOMPILER_TARGET=x86 -DTARGET_TYPE=static \
  -DENABLE_TESTS=ON -DBUILD_EXAMPLES=ON
cmake --build build/data --target example_all lsx_tests -j 2
cd build/data
ctest --output-on-failure -R '^example_(checksum|compress|config|crypto|logger|protocol|serialize)$'
./x86/bin/lsx_tests test_checksum.cpp test_compress.cpp test_config.cpp test_configstore.cpp \
  test_crypto.cpp test_logger.cpp test_protocol.cpp test_serialize.cpp
./x86/bin/lsx_tests FrameParser.EscapedLastByteCompletesLengthFrameImmediately
```

最后一条是单独复查同一个回归用例，不应再计入总数。下表中的用例名省略了列标题指明的套件名；测试文件链接可查看完整断言。

## Checksum

[example_checksum.cpp](../../examples/example_checksum.cpp) · [test_checksum.cpp](../../examples/test_checksum.cpp)

| 功能及预期 | Checksum 用例 |
|---|---|
| CRC-8、CRC-16/Modbus、CRC-16/CCITT-FALSE、CRC-32 标准向量；Modbus 交换高低字节 | `Crc8StandardVector`、`Crc16ModbusStandardVector`、`Crc16CcittFalseStandardVector`、`Crc32StandardVector` |
| 分片、空片段、重置和多帧复用；64 KiB 输入与独立参考值一致 | `EverySplitAndResetForAllCrcTypes`、`Crc32Empty`、`IncrementalEqualsOneShot`、`ResetRestartsCalculation`、`LargeBufferDeterministic` |
| sum8、补码、xor8、Fletcher16；空输入、模加回绕 | `SimpleChecksums`、`Fletcher16StandardVector`、`EmptyAndWrappingSums` |

## Compress

[example_compress.cpp](../../examples/example_compress.cpp) · [test_compress.cpp](../../examples/test_compress.cpp)

| 功能及预期 | Compress 用例 |
|---|---|
| raw DEFLATE 压缩和解压、空输入、无提示自动扩容、指定长度、四个命名级别及二进制输入 | `DeflateInflateRoundtrip`、`DeflateEmptyReturnsEmpty`、`InflateAutoGrowWithoutExpectedSize`、`LevelAffectsSize`、`AllLevelsOnBinaryInput` |
| zlib 和 gzip 封装、独立压缩向量、可选头字段、Adler-32、CRC32 和 ISIZE | `ZlibRoundtrip`、`ZlibRejectsCorrupted`、`GzipRoundtripAndHeader`、`GzipRejectsCorruptedCrc`、`IndependentStreamsAndGzipOptionalHeader`、`Crc32MatchesChecksumModule`、`Adler32StandardVector` |
| RLE 值/计数对、空输入、长游程分段、非法计数和奇数长度 | `RleRoundtrip`、`RleSingleRunAndEmpty`、`RleLongRunSplitsAt255`、`RleRejectsOddAndZeroCount` |

固定向量覆盖 gzip 可选字段；存在 FHCRC 时核对头部 CRC。状态 API 可区分合法空输出与失败。另见 `GzipMembersSharePlainBudget`、`CheckedEmptyAndPlainLimits`、`RleCallerBuffers`。未对 64 MiB 上限做内存压力测试。

## ConfigStore、INIReader 和 GPIOReader

[example_config.cpp](../../examples/example_config.cpp) · [test_configstore.cpp](../../examples/test_configstore.cpp) · [test_config.cpp](../../examples/test_config.cpp)

| 功能及预期 | 套件与用例 |
|---|---|
| INI 文件、字符串与序列化；大小写、点号、注释、负数、十六进制、缺省值、布尔值、模板类型、旧式 Get | ConfigStore：`LoadParseAndTypedGet`、`CaseInsensitiveSectionAndKey`、`DottedSectionAndDottedKeyRoundtrip`、`InlineCommentsStripped`、`HexAndNegativeIntegers`、`DefaultValuesOnMissingAndInvalid`、`BoolVariants`、`TemplateGetSet`、`INIReaderCompatibleGet` |
| 保存、再加载、节与键枚举、存在性、删除、清空、失败时保留旧配置、并发读取 | ConfigStore：`SaveRoundtrip`、`SaveProducesValidIniWithSections`、`QueryHelpers`、`RemoveFiresCallbackAndFailsOnMissing`、`LoadErrorsAreReported`、`RefusesToReplaceNonRegularTarget`、`ConcurrentReadersDuringWrites` |
| 绑定初值、加载/写入同步、单个和全部解绑、增删回调、提交后通知及失败时不通知 | ConfigStore：`BindSyncsOnLoadAndSet`、`BindTypedVariables`、`UnbindStopsSync`、`UnbindAllDetachesValuesButKeepsCallbacks`、`ChangeCallbackFiresOnSet`、`LoadReplacesKeysAndNotifiesAfterCommit`、`FailedReloadPreservesBindingsAndSilencesCallbacks` |
| 旧版只读文件和 FILE* 解析、类型读取、节名枚举、BOM、续行、缺失文件和语法错误行号 | INIReader：`ParseBasicTypes`、`DefaultValuesOnMissing`、`SectionNameCaseInsensitive`、`CommentsAndBlankLinesIgnored`、`NonexistentFileReportsError`、`MissingValueWithEmptyDefault`、`FileStreamBomSectionsAndContinuation`、`FirstMalformedLineReported` |
| 模拟 value 文件读、写和初始错误标志 | `example_config` 中的 `checkSimulatedGpio` 验证高→低→高和文件实际内容；GPIOReader：`MissingValueFileReportsError` 验证缺少 value 时的错误分支 |

`CancelSkipsSnapshotAndRejectsInCallbackWait`、`WaitForCallbacksAndDetachBindingDuringNotification`、`CallbackFailureDoesNotDropSubsequentNotifications` 核对通知生命周期；`QuotedValuesAndSectionCaseRoundtrip`、`StrictNumericConversionAndConsistentBindDefault`、`EmptyValueAndClearNotificationSemantics` 核对扩展转义、数值范围及变更类型。

仅使用独立临时文件/目录。模拟不验证 sysfs 权限、方向、硬件电平或时序。ConfigServer 可通过 [可选套件](../../example/Optional/README.md) 在回环地址验收 HTTP 和 JSON 变更 API；不包含浏览器页面或真实部署环境。ConfigStore 的通过不等于服务已验收。

## Crypto

[example_crypto.cpp](../../examples/example_crypto.cpp) · [test_crypto.cpp](../../examples/test_crypto.cpp)

| 功能及预期 | 套件与用例 |
|---|---|
| AES-128/192/256、原始字节和字符串密钥；ECB/CBC/CTR 专用方法、统一分派及参考向量，包含部分 CTR 块 | Aes：`EcbStandardVectorAes128`、`EcbStandardVectorAes192`、`EcbStandardVectorAes256`、`CbcRoundtripAllKeySizes`、`CbcStandardVectorNist80038a`、`CtrRoundtrip`、`CtrStandardVectorAndPartialBlock`、`StringKeysAndDispatchAllModes` |
| 非法密钥、IV、块长度；PKCS#7 填充、去填充、整块追加和失败返回 | Aes：`InvalidKeyLengthRejected`、`BadIvRejected`、`Pkcs7PadUnpad`、`PaddingFullBlockAndInvalidBlockSizes`、`TamperedCbcDetectedByPadding` |
| SHA-256、HMAC-SHA256、长密钥、内嵌零字节、原始摘要及十六进制表示 | Hash：`Sha256StandardVectors`、`Sha256LongInput`、`HmacRfc4231Vector`、`HmacKeyLongerThanBlock`、`EmbeddedZerosInMessageAndKey` |
| Base64、Hex、非法编码与相等比较返回值 | Hash：`Base64StandardVectors`、`Base64RoundtripBinary`、`Base64RejectsInvalid`、`HexRoundtrip`、`ConstantTimeEquals` |

`MoveCopyAndReassignment`、`CheckedEmptyMessage`、`IndependentCbcAndCtrTwoBlocksAllKeys` 与 `CheckedEncodingsAndLineFolding` 覆盖移动状态、合法空消息、三种密钥长度和编码策略。固定密钥和 IV 只用于测试。填充失败用例不是消息认证证明；比较用例没有测量侧信道或证明执行时间恒定。

## Logger

[example_logger.cpp](../../examples/example_logger.cpp) · [test_logger.cpp](../../examples/test_logger.cpp)

| 功能及预期 | Logger 用例 |
|---|---|
| 四种级别的宏、直接 Log、运行时级别/输出切换与读取、显式刷新和析构刷盘 | `LevelFilteringEnforced`、`SwitchModeAndFlushBeforeDestruction`；示例还调用 ConsoleWriter |
| 格式化时间/线程/来源、缺省来源、FileWriter 独立输出、保留末尾 N 行、并发写入 | `LogMessageContainsMetadata`、`FormatterAndOneLineFileWriter`、`FileRotationRespectsMaxLines`、`ConcurrentMultiThreadWrites` |

`SharedPathUsesOneWindowAcrossWriters`、`ReopenRestoresPhysicalLinesAndNormalizesEndings`、`ModeSwitchRetainsMostRecentWindow`、`FailedOpenIsObservable` 和 `RolloverFailurePreservesSnapshotAndCanRecover` 核实窗口恢复及错误状态。文件验证在新建临时文件内完成，未覆盖磁盘满、跨进程争用和进程崩溃时的持久性。控制台输出可目视检查，自动断言集中在文件内容、过滤与格式字段，不比对具体时间和线程编号。

## Protocol

[example_protocol.cpp](../../examples/example_protocol.cpp) · [test_protocol.cpp](../../examples/test_protocol.cpp)

| 功能及预期 | FrameParser 用例 |
|---|---|
| 寻找帧头、重叠前缀、噪声、帧尾、单字节和批量输入、粘包和半包 | `BasicHeaderEnderExtraction`、`NoiseBeforeHeaderIgnored`、`OverlappingPartialHeader`、`RetainsLongestOverlappingHeaderPrefix`、`StickyPacketsMultipleFrames`、`HalfPacketAcrossFeeds` |
| 1/2/4 字节小端长度、非零偏移、空载荷；启用/关闭转义、分隔符和长度两种模式 | `LengthFieldMode`、`LengthFieldTwoByteLittleEndian`、`LengthFieldFourBytesWithOffsetAndEmptyPayload`、`EscapeByteHandling`、`EscapedDelimiterPrefixStaysInPayload`、`DisableEscapeRestoresLiteralByte`、`EscapedLastByteCompletesLengthFrameImmediately` |
| 校验与收帧回调、拒收计数、超长保护、重置、批量提取、剩余长度和载荷视图 | `CheckCallbackRejectsBadFrame`、`OversizedFrameRejected`、`ResetClearsState`、`ExtractFramesBatch`、`ContentOfStripsHeaderEnder` |
| 帧尾末字节相同但不能成帧；回调内重置、切换分隔符并触发嵌套帧 | `DelimiterSuffixAloneIsPayloadAtEverySplit`、`CallbackCanResetAndSelectNextDelimiter` |
| 回调重入的所有分片位置、异常后半帧恢复、CRC8 空内容语义 | `NestedFrameAtEverySplitKeepsOuterViewAndPending`、`ExceptionsLeaveNextFrameIndependent`、`Crc8CoverageIncludesChecksumOnlyFrame` |

本次变更：长度帧按**解码后的字节数**结算。转义符本身不计长度，被转义的字节计一次；如果它恰好是末字节，该次 `feed` 就触发回调，不等待或吞掉下一帧首字节。按分隔符定帧时，被转义的字节仍不参与帧尾匹配。

## Serialize

[example_serialize.cpp](../../examples/example_serialize.cpp) · [test_serialize.cpp](../../examples/test_serialize.cpp)

| 功能及预期 | Serialize 用例 |
|---|---|
| 定宽有符号和无符号整数、浮点、布尔、小端布局、varint、ZigZag | `FixedWidthRoundtrip`、`LittleEndianLayout`、`VarintBoundaries`、`VarintCompactForSmallValues`、`VarintZZSignedRoundtrip`、`VarintZZSmallNegativeCompact` |
| 字符串、字节串、TLV 的四种线路类型、未知标签、顺序、缓冲复用 | `StringRoundtrip`、`BinaryBytesWithZeros`、`TLVRoundtrip`、`TLVFieldOrderPreserved`、`FixedAndSignedTlvWireLayout`、`UnknownFieldSkipped`、`MessageRoundtripProtocol`、`WriterClearReuses`、`LargePayloadRoundtrip` |
| 指针/向量读取、跳过、位置和剩余长度、失败状态、越界、截断、溢出、未知线路类型 | `SkipHonorsReaderBoundsAndFailureState`、`TruncatedReadFailsGracefully`、`TruncatedStringFailsGracefully`、`VarintOverflowFailsGracefully`、`UnknownWireTypeFailsGracefully`、`TLVLengthBeyondBufferFails`、`EmptyBufferReadsFailGracefully`、`TruncatedFixedFieldsPreserveErrorAndPosition` |
| TLV 定宽数值、完整编号范围、负数和跳过、长度限额、Writer 自引用 | `PrivateTagRangeAndTypedFixedFields`、`SignedTagAndSkippingUnknownFieldWithoutCopying`、`WriterCanReuseOwnOutputSafely`、`FixedFieldSizeContractIsCheckedBeforeKeyWrite` |

有符号 TLV 读出的是 ZigZag 编码值，用 `BinaryReader::decodeZigZag(f.varint)` 解码。未知 tag 用 `readFieldHeader()` 配合 `skipFieldPayload()` 跳过，未知 wire type 会报错。超出调用方限定的长度返回 `FieldTooLarge`，未超限但超出剩余缓冲区则为 `OutOfBounds`。

## 平台边界

Config 和 Logger 的临时文件示例及对应测试使用 POSIX 接口，Windows 构建不注册。其余组件在目标工具链和架构上是否编译、运行，以对应平台的实测记录为准。上述检查不替代 ARM 实机、Windows、第三方协议栈互操作或性能验收。
