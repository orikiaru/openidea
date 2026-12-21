# 锁

自有代码的锁在 `oi_lock.h`。单线程编译下普通 `Mutex`、`SpinLock` 和 `MutexCond` 的加锁和等待是空操作。后台线程或跨线程析构共享状态需要真实同步时，使用两种线程构建都生效的 `NativeMutex`、`NativeMutexGuard` 和 `NativeMutexCond`。不得持锁跨挂起，也不得在 poll 线程阻塞等待。

## 接口

| 用途 | 声明 |
| --- | --- |
| 这一组锁的说明 | [`oi_lock.h`](../../cbaselib/base/inc/oi_lock.h#L15) |
| 互斥 | [`Mutex`](../../cbaselib/base/inc/oi_lock.h#L188) |
| 条件等待 | [`MutexCond`](../../cbaselib/base/inc/oi_lock.h#L224) |
| 真实跨线程互斥、守卫和等待 | `NativeMutex`、`NativeMutexGuard`、`NativeMutexCond` |
| 互斥的守卫 | [`MutexGuard`](../../cbaselib/base/inc/oi_lock.h#L285) |

```cpp
::OI::Thread::MutexGuard stLock(m_stMutex);
while (!bReady)
{
	m_stCond.Wait(m_stMutex);
}
```

> **注意：** 不直接写 `std::mutex`、`std::lock_guard`、`std::condition_variable`。要新的等待方式，先补 `oi_lock.h` 的单线程和多线程两套。

> **注意：** `MutexCond` 不带条件参数。等待写成 `while (条件不满足) { Wait(...); }`。带超时的用 `WaitUntil` 的返回值离开循环。

> **注意：** 单线程下普通锁不提供真实同步；要等网络或定时器，改走 poll，不要靠锁空等。

> **注意：** 锁守卫不可复制或移动，两种线程构建均在编译期拒绝，按作用域持有和释放。

> **注意：** `MutexGuard`、`SpinLockGuard`、`NativeMutexGuard` 在 `co_await` 或 `yield` 之前结束。多线程 `Mutex` 由加锁线程持有，协程恢复时可能换工人。单线程的 `Mutex` 和 `SpinLock` 是空实现，挂起期间别的协程仍会改数据。`NativeMutex` 在单线程构建里也是真锁。恢复后重新加锁，再查条件。
