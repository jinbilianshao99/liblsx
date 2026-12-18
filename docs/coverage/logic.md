# Bus、Channel、LockManager、Result、StateMachine 功能验收

按[总表](README.md)配置并构建示例与 `lsx_tests` 后，在 Linux 默认 x86 构建目录运行。第一条命令只运行示例；第二条仅筛选这五个模块的测试（也属于 CTest 的 `lsx_deep_tests`）：

```sh
ctest --output-on-failure -R '^example_(bus|channel|lock|result|statemachine)$'
./x86/bin/lsx_tests test_bus.cpp test_channel.cpp test_lock.cpp test_result.cpp test_statemachine.cpp
```

每节列出可执行示例和对应的 `LSX_TEST` 名。这里只核对公开功能及关键边界，不把一次并发运行视为对所有时序的证明。

## Bus

[`example_bus`](../../examples/example_bus.cpp) 用 Unix 域 socketpair 注入 fd，逐笔核对请求字节与响应。[`lsx_tests test_bus.cpp`](../../examples/test_bus.cpp)：

| 功能 | 断言用例 |
|---|---|
| I²C 开关、从机地址、借用与移交 fd、模拟探测 | `I2cBus.OpenInjectAndClose`、`I2cBus.OwnedDescriptorClosedAtDestruction`、`I2cBus.ProbeOnInjectedFd` |
| 未打开、零地址拒绝 | `I2cBus.OperationsWithoutOpenFail`、`I2cBus.InvalidSlaveAddressRejectedOnRealOpen` |
| 8 位寄存器地址读写 | `I2cBus.WriteRegister8InjectPath`、`I2cBus.ReadRegister8InjectPathEcho` |
| 16 位大端地址、连续读写、裸收发、长度与短响应 | `I2cBus.WriteRegister16InjectPath`、`I2cBus.ReadRegister16AndBlockWireOrder`、`I2cBus.RawReadWriteInjectEcho`、`I2cBus.BlockLengthValidation`、`I2cBus.ShortReplyIsNotSuccessful` |
| SPI 开关、所有权、模式、位宽、速率、位序参数与非法配置 | `SpiBus.OpenInjectAndClose`、`SpiBus.OperationsWithoutOpenFail`、`SpiBus.ConfigInjectPath` |
| 全双工、临时传输速率不修改默认值、半双工读写、并发回显数据归属 | `SpiBus.TransferInjectEcho`、`SpiBus.WriteAndReadAreUnidirectional`、`SpiBus.ConcurrentTransfersSerialized` |
| SPI 空发送、非法读长度、响应提前结束 | `SpiBus.TransferEmptyRejected`、`SpiBus.ReadLengthValidation`、`SpiBus.ShortReplyIsNotSuccessful` |

`DriverMustCompleteEveryMessage`、`BothBackendsEnforceAddressRange`、`DescriptorFlagsLengthDirectionAndSpeed` 及 `ClosedDescriptorsCannotReopenOrQuery` 核对组合消息完整性、从机地址、方向和 fd 生命周期。

**边界与未验收项：**设备与注入入口均要求 I²C 地址 0x03～0x77。注入 fd 会检查有效性；关闭后不能重新打开该注入实例。SPI 单向读不再通过模拟 fd 写占位数据。写块最多 8191 字节载荷，另占一个地址字节。真实驱动、I²C 应答及重复起始、SPI 实际频率、位序和片选时序待目标板验收。

## Channel

[`example_channel`](../../examples/example_channel.cpp) 演示单槽满时保留消息、重试、截止时间、生产消费与关闭后排空。[`lsx_tests test_channel.cpp`](../../examples/test_channel.cpp)：

| 功能 | 断言用例 |
|---|---|
| 非零容量，阻塞收发、立即尝试、FIFO、重复关闭 | `Channel.RejectsZeroCapacity`、`Channel.DrainsInOrderAfterClose` |
| `WouldBlock`、`Timeout`、`Closed`，移动所有权、到期但已就绪 | `Channel.FailedSendPreservesMoveOnlyMessage`、`Channel.DeadlineAndReadyState` |
| 空/满互相唤醒，关闭唤醒限时与阻塞调用，保留未发送消息 | `Channel.SendWakesReceiver`、`Channel.ReceiveWakesSender`、`Channel.CloseWakesAllWaiters`、`Channel.CloseReleasesBlockingCallsAndPreservesInput` |
| 多生产者/消费者逐条核对，构造异常后空位可用 | `Channel.MultipleProducersAndConsumers`、`Channel.FailedConstructionLeavesSpaceAvailable` |

`PerProducerOrderWithSingleReader`、`FailedEnqueuePassesSpaceToAnotherSender`、`ContendedDeadlineStillChecksReadiness` 和 `ReceiveMoveConstructsWithoutAssignmentOrExtraTags` 验证逐生产者 FIFO、失败让位、锁竞争与移动语义。条件等待的截止时间不保证整个调用的最坏时延。

## LockManager

[`example_lock`](../../examples/example_lock.cpp) 演示独占和共享、延迟与限时获取、反序转账、生产者通知。[`lsx_tests test_lock.cpp`](../../examples/test_lock.cpp)：

| 功能 | 断言用例 |
|---|---|
| 互斥、递归、定时、延迟加锁，`try_lock`、`try_lock_for`、非定时回退、`owns_lock` | `LockGuard.MutexExclusiveAccess`、`LockGuard.RecursiveMutexAllowsReentry`、`LockGuard.TimedMutexHoldAndRelease`、`LockGuard.DeferredTimedAndFallbackOwnership` |
| 共享与独占冲突、读者并行、`try_lock_shared`、`try_lock_shared_for`、回退与所有权 | `SharedLockGuard.TimedTryLockFailsWhileExclusiveHeld`、`SharedLockGuard.ReadersParallelWriterExclusive` |
| 双锁反序获取、三锁同时持有及异常退出后释放 | `MultiLockGuard.DeadlockAvoidanceDualOrder`、`MultiLockGuard.TripleLockGuard` |
| 两种 wait 重载、重新持锁、提前通知不绕过谓词、单播和广播 | `Condition.ManualPredicateLoopReacquiresLock`、`Condition.PredicateWaitAvoidsSpuriousWakeup`、`Condition.NotifyAllWakesEveryone` |

`WaitAcceptsCopyOnlyAndMoveOnlyPredicates`、`TimedCustomMutexDispatch`、`TwoValuesAlreadyPublishedAreConsumedOnceEach` 验证谓词构造、定时共享锁和先到消息。

## Result

[`example_result`](../../examples/example_result.cpp) 演示端口解析、默认值、成功变换、错误保留和 void 返回。[`lsx_tests test_result.cpp`](../../examples/test_result.cpp)：

| 功能 | 断言用例 |
|---|---|
| Ok/Err、分支判断、取值与错误、默认错误类型、`valueOr` | `Result.OkCarriesValue`、`Result.ErrCarriesError`、`Result.DefaultErrorTypeIsString`、`Result.ValueOrReturnsFallbackOnErr` |
| `map` 变换、失败不调用回调、同型值与错误、常量和可修改访问、跨分支赋值 | `Result.MapTransformsValue`、`Result.MapSkippedOnErr`、`Result.ChainedMapPattern`、`Result.IdenticalValueAndErrorTypes` |
| void 特化、`OkVoid`、枚举错误、只移动类型、拷贝与结构体 | `Result.VoidSpecializationSuccess`、`Result.VoidSpecializationFailure`、`Result.VoidOkHelper`、`Result.CustomErrorAndMoveOnlyValue`、`Result.CopyAndMoveSemantics`、`Result.StructPayloadRoundtrip` |

`BranchChangesAndAssignmentException`、`VoidOnlyConstructsAnErrorWhenNeeded`、`RvalueMappingAndFallbackTransferOwnership` 和 `VoidAndReferenceMapAndSafeTemporaryAccess` 验证分支切换、无值成功、移动及临时结果。只在匹配分支上取值/取错；这里不以故意触发调试版断言退出作为成功用例。

## StateMachine

[`example_statemachine`](../../examples/example_statemachine.cpp) 演示条件派发、守卫、层次、通配、计数、时间驱动、观察、历史与恢复。[`lsx_tests test_statemachine.cpp`](../../examples/test_statemachine.cpp)：

| 功能 | 断言用例 |
|---|---|
| 注册、状态查询、条件过滤、宽容与严格模式、入口出口、守卫、动作、自转换 | `StateMachine.BasicTransitions`、`StateMachine.ConditionalDispatchFiltersStaleEvents`、`StateMachine.NoTransitionAndStrictMode`、`StateMachine.EntryAndExitActions`、`StateMachine.TransitionActionAndGuard`、`StateMachine.SelfTransitionTriggersExitEntry` |
| 通配与精确优先、父级回退、子级覆盖 | `StateMachine.AnyTransitionWildcard`、`StateMachine.ExactBeatsWildcard`、`StateMachine.HierarchicalParentFallback`、`StateMachine.ChildOverridesParent` |
| 手动 tick 到期、同一时刻的事件快照、重新进入后重计时 | `StateMachine.TimeoutViaTick`、`StateMachine.SimultaneousTimeoutsUseSnapshot`、`StateMachine.TimeoutRearmedOnReentry` |
| 重入排队、并发串行化、派发过程中追加规则与观察者 | `StateMachine.ReentrantDispatchIsQueued`、`StateMachine.ConcurrentDispatchSerialized`、`StateMachine.RegistrationsDuringDispatchApplyToLaterEvents` |
| 成功与失败观察、守卫拒绝历史、限长和清空、DOT 节点与边 | `StateMachine.ObserverSeesAllAttempts`、`StateMachine.GuardRejectedRecordedInHistory`、`StateMachine.HistoryAndLimit`、`StateMachine.DotExportContainsStatesAndEdges` |
| 枚举以外的状态与事件、强制恢复 | `StateMachine.GenericStringStateAndEvent`、`StateMachine.GenericIntegerStateAndEvent`、`StateMachine.ForceStateForRecovery` |
| TimerWheel 自动超时、切换状态、销毁时取消或等待在途回调、旧超时过滤 | `StateMachineTimer.TimerWheelDrivesTimeout`、`StateMachineTimer.DestructionCancelsPendingTimeoutAndDisablesObserver`、`StateMachineTimer.DestructionWaitsForActiveDispatch`、`StateMachineTimer.ForcedStateIgnoresTimeoutFromPreviousState` |

`CallbackExceptionsRespectCommitAndDiscardQueuedWork`、`FirstResultAndConditionalGeneration`、`AddingRulesPreservesActiveDeadline`、`RestoreAndEntryExceptionNotifyTimerAdapter` 和 `DotEscapesAndMatchesNodeIds` 核对异常后的状态、定时、重入结果和图形导出。DOT 检查输出文本，不代表已调用 Graphviz 渲染；TimerWheel 验证事件结果，不代表实时精度承诺。
