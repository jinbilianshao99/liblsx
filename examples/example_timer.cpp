// 用 future 等待回调完成，避免根据固定休眠时间猜测回调是否已执行。
#include "example_check.h"
#include "Timer/lsx_timer.h"

#include <chrono>
#include <future>
#include <thread>

namespace tmr = LSX_LIB::Timer;
using namespace std::chrono_literals;

int main() try
{
    std::promise<void> once_done;
    std::promise<void> periodic_done;
    auto once = once_done.get_future();
    auto periodic = periodic_done.get_future();
    int calls = 0; // 只有 TimerWheel 的工作线程读写，shutdown 后由主线程验证。
    tmr::TimerWheel wheel;
    wheel.start();
    const auto single = wheel.scheduleOnce(25, [&] { once_done.set_value(); });
    const auto repeated = wheel.schedulePeriodic(20, [&] {
        if (++calls == 2)
            periodic_done.set_value();
    });
    example::check(single.isValid() && repeated.isValid(), "注册一次性及周期定时器");
    example::check(once.wait_for(2s) == std::future_status::ready &&
                   periodic.wait_for(2s) == std::future_status::ready, "等待定时回调");
    example::check(wheel.cancel(repeated) && !wheel.isActive(repeated), "取消周期定时器");
    wheel.shutdown();
    example::check(calls >= 2 && wheel.size() == 0 && !wheel.scheduleOnce(10, [] {}).isValid(),
                   "关闭后释放定时器并拒绝新任务");

    tmr::Stopwatch sw;
    std::this_thread::sleep_for(15ms);
    example::check(sw.elapsedMs() >= 15 && sw.elapsedSeconds() >= 0.015, "计时单位");
    sw.restart();
    std::this_thread::sleep_for(5ms);
    example::check(sw.elapsedUs() >= 5000, "重启计时");
    tmr::Deadline deadline(15);
    std::this_thread::sleep_for(20ms);
    const tmr::Deadline never(0);
    example::check(deadline.expired() && deadline.remainingMs() == 0 &&
                   !never.expired() && never.remainingMs() == -1, "截止时间及永不超时模式");
    std::cout << "调度、取消、计时与截止时间验证通过\n";
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
