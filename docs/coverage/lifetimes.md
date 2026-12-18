# Thread、Timer、EventBus、Memory、IPC 功能验收

按[总表](README.md)构建后，在 Linux 默认 x86 构建目录内执行：

```sh
ctest --output-on-failure -R '^example_(thread|timer|eventbus|memory|ipc)$'
./x86/bin/lsx_tests test_thread.cpp test_timer.cpp test_eventbus.cpp test_memory.cpp
ctest --output-on-failure -L '^ipc$'
```

文中列出示例、用例名和验收范围。各组中涉及调度的时间上限用于发现卡住的回调，不是实时性指标。IPC 用例逐个注册；跳过不等于通过。

## Thread

[example_thread](../../examples/example_thread.cpp) 用停止请求、状态检查点和 future 完成等待，演示重启、一次和周期调度、直接任务及有返回值的任务。[test_thread.cpp](../../examples/test_thread.cpp)：

| 功能 | 断言用例 |
|---|---|
| 启停、空任务、未启动停止、协作式暂停与继续 | `ThreadWrapper.StartStopRunsTask`、`ThreadWrapper.StopWithoutStartIsSafe`、`ThreadWrapper.StartWithoutTaskIsRejected`、`ThreadWrapper.PauseResumeStateTransitions` |
| 异常恢复、停止可见性、重启、兼容参数、任务完成后再次启动 | `ThreadWrapper.TaskExceptionDoesNotCrash`、`ThreadWrapper.StopRequestedVisibleImmediately`、`ThreadWrapper.RestartWorks`、`ThreadWrapper.LegacyDetachedFlagStillWaitsForTaskOnStop`、`ThreadWrapper.CanStartAgainAfterTaskReturns` |
| 延时和周期调度、多个任务、拒绝非正周期、异常后继续 | `Scheduler.OnceTaskRunsAfterDelay`、`Scheduler.PeriodicTaskExecutesRepeatedly`、`Scheduler.MultiplePeriodicTasksIndependent`、`Scheduler.NonpositivePeriodicIntervalDoesNotRun`、`Scheduler.PeriodicTaskExceptionDoesNotKillLoop` |
| 空调度器关闭、释放捕获资源、回调内请求停止与两个外部等待者、关闭后复用 | `Scheduler.ShutdownWithoutTasksIsSafe`、`Scheduler.FinishedOnceTaskReleasesCaptureWhileIdle`、`Scheduler.WorkerStopStillWaitsForExternalShutdown` |
| 线程池并发、有返回值任务、future 异常、直接接口空任务和异常隔离 | `ThreadPool.FutureReturnsComputedValue`、`ThreadPool.ConcurrentTasksAllComplete`、`ThreadPool.TasksRunOnMultipleWorkerThreads`、`ThreadPool.VoidTasksAndExceptions`、`ThreadPool.DirectTasksIsolateExceptionsAndKeepWorkerAlive` |
| 停止接单、排空、内部和外部关闭竞合 | `ThreadPool.RequestStopRejectsNewWorkAndDrainsQueue`、`ThreadPool.ConcurrentShutdownWaitsForQueuedWork`、`ThreadPool.WorkerShutdownCanCoincideWithExternalShutdown` |

`ReleaseRetiredTasksOutsideLocks`、`ConcurrentExtensionReplacement`、`PendingCaptureCanReenterShutdown` 和 `MovesOwnedArgumentsAndPreservesExplicitReferences` 另测任务回收与仅移动参数。

已进入的任务不能被强制挂起或退出。Scheduler 回调内调用 shutdown 只向本组请求停止；外部调用等待本组回调退出，等待过程中不接收新调度，完成后可重新使用。ThreadPool 关闭后不能复用；通过 IThreadPool 的直接任务没有 future，异常写入标准错误。由工作线程之外的所有者销毁对象。ICommunicator 和 ThreadWrapper 的扩展注入接口是预留入口，不代表内建消息传输服务。

## Timer

[example_timer](../../examples/example_timer.cpp) 验证定时句柄、取消后捕获对象释放、跨周期保存闭包状态、关闭、计时和期限。[test_timer.cpp](../../examples/test_timer.cpp)：

| 功能 | 断言用例 |
|---|---|
| 启停、参数、一次性截止时间 | `TimerWheel.StartStopIdempotent`、`TimerWheel.InvalidParamsRejected`、`TimerWheel.OnceFiresAfterDelay`、`TimerWheel.OnceDoesNotFireBeforeDeadline` |
| 周期、回调内取消和再调度、按值捕获可变状态跨周期递增 | `TimerWheel.PeriodicFiresRepeatedly`、`TimerWheel.CancelFromInsideCallback`、`TimerWheel.ScheduleFromInsideCallback`、`TimerWheel.PeriodicMutableStateSurvivesRequeue` |
| 取消、释放资源时可重入、独立实例和多任务 | `TimerWheel.CancelBeforeFirePreventsTrigger`、`TimerWheel.CancelReleasesCaptureOutsideLock`、`TimerWheel.MultipleWheelsIndependent`、`TimerWheel.ManyTimersSingleThread` |
| 拒收、取消待执行任务、回调关闭后外部等待、析构 | `TimerWheel.ScheduleAfterShutdownReturnsInvalid`、`TimerWheel.ShutdownCancelsPending`、`TimerWheel.CallbackShutdownAndExternalJoin`、`TimerWheel.DestructorsShutsDownAutomatically` |
| 时长、重启、到期和永不超时 | `Stopwatch.MeasuresElapsedMs`、`Stopwatch.ElapsedSecondsIsConsistent`、`Deadline.ExpiredAfterTimeout`、`Deadline.NeverExpiresWithZero`、`Deadline.RemainingCountsDown` |

`EarliestTaskPreemptsDistantDeadline` 与 `ConcurrentRestartAndSnapshot` 验证队首唤醒和并发计时快照。取消立即移除排队节点并在锁外释放队列持有的闭包，不会等待工作线程已经取走的回调。若引用的外部资源即将被销毁，应在外部线程调用 shutdown 等待退出。关闭后的实例不再启动。

## EventBus

[example_eventbus](../../examples/example_eventbus.cpp) 展示嵌套转发、退订和并发计数。[test_eventbus.cpp](../../examples/test_eventbus.cpp)：

| 功能 | 断言用例 |
|---|---|
| 按类型发布、多订阅者、无订阅者、手动退订 | `EventBus.SubscribeAndPublish`、`EventBus.MultipleSubscribersAllNotified`、`EventBus.TypesAreIsolated`、`EventBus.PublishWithNoSubscriberIsNoop`、`EventBus.UnsubscribeStopsDelivery` |
| 回调内嵌套发布、订阅、自退订、捕获对象释放触发另一退订 | `EventBus.NestedPublishInsideHandler`、`EventBus.SubscribeInsideHandler`、`EventBus.UnsubscribeInsideHandler`、`EventBus.UnsubscribeReleasesNestedSubscriptionOutsideLock` |
| 复制、移动、总线销毁使句柄失效 | `EventBus.CopiedSubscriptionSingleUnsubscribe`、`EventBus.MovedSubscriptionStillWorks`、`EventBus.BusDestroyInvalidatesSubscriptions` |
| 并发投递总数、同一回调对象跨发布保存状态 | `EventBus.ConcurrentPublishDeliversAllEvents`、`EventBus.MutableSubscriberKeepsStateBetweenPublications` |

`SameHandleConcurrentCancellationAndCheck`、`SnapshotChecksCancellationAndDefersNewMembers`、`EmptyRejectedAndThrowStopsOnlyCurrentPublication` 与 `UnsubscribeDoesNotAwaitAlreadyEnteredHandler` 检查共享句柄、快照、异常和在途取消。分发在调用线程同步发生，不同线程可同时调用同一回调。退订不能撤回正在执行的调用。共享数据需同步；销毁总线前应先停止并等待发布、订阅及退订线程退出。

## Memory

[example_memory](../../examples/example_memory.cpp) 覆盖字节偏移、原始指针与容器接口、固定记录长度、队满/队空、可用容量、窥视、回绕、有限超时、清空及共享段复用。[test_memory.cpp](../../examples/test_memory.cpp) 和 [test_gapfill.cpp](../../examples/test_gapfill.cpp)：

| 功能 | 断言用例 |
|---|---|
| Buffer 分配和调整、按偏移读写，Pipe 字节流、窥视和跨线程读写 | `Buffer.ConstructAndResize`、`Buffer.WriteReadAtOffsets`、`Pipe.WriteThenReadRoundtrip`、`Pipe.PeekDoesNotConsume`、`Pipe.BlockingWriteReadAcrossThreads` |
| FIFO 和 Queue 顺序、窥视、并发生产消费 | `FIFO.PushPopOrder`、`FIFO.ConcurrentProducerConsumer`、`QueueModule.PushPopOrder`、`QueueModule.PeekDoesNotRemove`、`QueueModule.ConcurrentPushPop` |
| 环形队列回绕、排空和窥视 | `CircularQueue.WrapAroundPreservesOrder`、`CircularQueue.EmptyCheckAfterDrain`、`QueueModule.CircularQueuePeekAfterV06Fix`、`QueueModule.CircularQueuePeekConcurrentRegression` |
| 固定块队列、容量、跨线程传递、负超时、固定管道长度和超时 | `FixedSizeQueue.PutGetRoundtripInBlocks`、`FixedSizeQueue.CapacityLimitEnforced`、`FixedSizeQueue.MultiThreadTransfer`、`CircularFixedSizeQueue.NegativeTimeoutWaitsForDataAndSpace`、`FixedSizePipe.SizesPointersAndTimeouts` |
| 共享段创建、第二对象附加、偏移、所有者分离后必须先销毁才能复用 | `SharedMemory.CreateWriteReadDestroy`、`SharedMemory.SecondProcessOrObjectOpensSameRegion`、`SharedMemory.WriteReadOffsets`、`SharedMemory.DetachedOwnerCannotLoseSegmentOnReuse` |
| Linux 映射前拒绝负地址或零长度；寄存器接口类型 | `BRAMMapper.RejectsInvalidRangeBeforeMapping`、test_memory.cpp 中的 RegisterAccess 静态断言 |

新增 `OnlyCreatingProcessCanRemoveSegment` 验证单线程 fork 后仅创建进程可销毁共享段，非跨进程数据同步验收。另测 `VectorReadsAreSizedToAvailableData`、`ClearReleasesOldElementsAfterUnlock`、`SimulatedToolStatusAndOutput`。裸指针和借用引用要求外部排除并发修改。仅在 Linux 检查 BRAM 参数和模拟寄存器工具状态，不访问实际物理内存，不运行 devmem，不代表板级读写验收。

## IPC

[example_ipc](../../examples/example_ipc.cpp) 验证受控路径、固定字节数分段读取、双向回环、超时、断开和唤醒。 [test_ipc.cpp](../../examples/test_ipc.cpp)：

| 功能 | 断言用例 |
|---|---|
| 连接失败、保留已有文件、重复监听保护、清理路径 | `IpcSocket.ConnectToNonexistentServerFails`、`IpcSocket.FailedCreateAndClosePreserveExistingFile`、`IpcSocket.SecondServerPreservesFirstListener`、`IpcSocket.ServerCloseRemovesSocketFile` |
| 双向回环、累计接收 1 MiB、连续客户端 | `IpcSocket.ClientServerRoundtrip`、`IpcSocket.LargePayloadRoundtrip`、`IpcSocket.SequentialClientsOnSameServer` |
| 超时、未连接时收发、对端关闭 | `IpcSocket.ReceiveTimeoutReturnsZero`、`IpcSocket.SendBeforeClientAcceptedFails`、`IpcSocket.ClientDetectsServerClose` |
| 关闭唤醒等待中的 accept 并复用路径，阻塞接收时可发送及关闭 | `IpcSocket.CloseInterruptsAcceptAndAllowsReuse`、`IpcSocket.ConcurrentReceiveAllowsSendAndClose` |

仅 POSIX 文件系统路径形式的 AF_UNIX。独立系统调用预检仅在明确无权限或不支持时跳过依赖监听的项目，库调用失败正常报错。没有服务端的失败路径和已有文件保护不依赖监听。连接队列已满时客户端可能立即返回失败。同一方向串行，收发可并发；超时配置应用于后续等待。先 close，再等待相关线程退出，最后销毁实例。推荐用 `receiveWithStatus` 区分超时和 EOF，用 `sendWithProgress` 获取部分发送进度。测试包括 `TransferStatusBeforeConnect`、`ActivePeerTimeoutEofAndReconnect` 与 `RelativeNameSurvivesChdir`。
