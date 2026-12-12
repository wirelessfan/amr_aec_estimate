# src/freertos：FreeRTOS 移植

以 `D:\bw\freertos_bw` 为基础，把产品固件用的 FreeRTOS 搬到本工程，由
`FREERTOS_ENABLE` 控制：

```sh
make FREERTOS_ENABLE=1 check    # 起调度器，原有的测试在任务里跑
make check                      # 默认 0，不编 FreeRTOS，行为与以前一样
```

## 来源

| 本工程 | 来源（freertos_bw） | 改动 |
| --- | --- | --- |
| `kernel/`（tasks.c、queue.c、list.c、timers.c、event_groups.c、stream_buffer.c、heap_4.c、GCC/ARM_CA7 端口） | `Platform/Os/FreeRTOS/Source`，内核 V10.3.1、端口头文件 V10.1.1 | 原样不改，MIT 许可留在每个文件头 |
| `FreeRTOSConfig.h` | `Projects/t4mod/common/main_entry/FreeRTOSConfig.h` | 和板子有关的项按 `DEVICE` 分开，见下 |
| `bsp_gic.c/.h` | `Projects/t4mod/common/bsp/bsp_gic.c/.h` | 只有基地址和处理函数表大小按 `DEVICE` 分开 |
| `freertos_hooks.c` | `recovery/src/private/recovery_hooks.c` | 去掉 U560 的 MMU/cache、串口；断言改成带退出码结束 |
| `portASM_wrap.S` | — | 壳文件，让 `kernel/.../portASM.s` 走现有的 `%.S` 规则 |
| `freertos_app.c`、`freertos_port.h` | — | 新写：入口和自检 |

## 和产品配置的差别

`FreeRTOSConfig.h` 以产品 t4mod 的为准，不同的只有：

| 项 | 产品 U560 | 本工程 qemu_virt | 原因 |
| --- | --- | --- | --- |
| GIC 分发器 / CPU 接口 | `0x65001000` / `+0x1000`（GIC-400） | `0x08000000` / `+0x10000` | QEMU virt 的内存布局 |
| 优先级级数 | 32 | 256 | QEMU 的 GICv2 模型实现 8 位 |
| `configMAX_API_CALL_INTERRUPT_PRIORITY` | 18（移位后 `0x90`） | 144（不移位，也是 `0x90`） | 寄存器里的值相同 |
| `configCPU_CLOCK_HZ`（CNTFRQ 读到 0 时的后备值） | 26 MHz | 62.5 MHz | 定时器频率 |
| `configUSE_IDLE_HOOK` | 1 | 0 | 没有待机处理 |
| `configUSE_TICKLESS_IDLE` | 1 | 0 | 没有 `bw_power` 的休眠 |
| `configTOTAL_HEAP_SIZE` | 960 KB | 256 KB | 只有任务栈和 TCB |
| `configGENERATE_RUN_TIME_STATS` | 1 | 0 | QEMU 的耗时没有意义 |
| SystemView | 有 | 没有，只留一个 `traceTASK_SWITCHED_IN()` 计数 | 自检用 |

其余（优先级数 16、tick 1 kHz、`configUSE_TASK_FPU_SUPPORT 1`、栈溢出检测方法 2、定时器任务等）
与产品一致。tick 也是通用定时器的 CNTV（PPI 27，优先级 0xF0）。

## 两块板子

`make DEVICE=qemu_virt|u560`（`mk/device.mk`），对应宏 `DEVICE_QEMU_VIRT` / `DEVICE_U560` 其中一个是 1。
U560 那一侧 FreeRTOS 和 GIC 的配置已经按产品写好，但启动代码、链接脚本、串口还没移过来，
`make DEVICE=u560` 现在会直接报错并说明缺什么。

## 用浮点的规矩

- 端口是 `configUSE_TASK_FPU_SUPPORT 1`：**任务用到浮点之前必须先调 `vPortTaskUsesFPU()`**
  （`printf` 的 `%f` 也算）。没调的任务默认不保存浮点寄存器，被别的任务切换一次，自己寄存器里的值就变了。
  产品固件是同一个端口，同样没有调这个函数，所以 Phase 3 要专门审一遍。
- 中断服务程序里不要用浮点（包括会被它调进去的库函数）。端口进 IRQ 时不保存浮点寄存器，
  中断里一用就会破坏被打断的任务。确实要用就把处理函数写成 `vApplicationFPUSafeIRQHandler`。
- 新加中断：优先级数值要大于等于 `configMAX_API_CALL_INTERRUPT_PRIORITY` 才能在里面调
  `...FromISR` 接口；处理函数登记到 `bsp_gic_register_handler()`。

## `FREERTOS_ENABLE=1` 时多了哪些自检

原有的测试一行没改，只是从 `main` 搬到 app 任务里跑（`app_run_tests()`）。之后依次检查：

1. tick 在走（`vTaskDelay(10 ms)`）。
2. 队列往返：app 任务发请求，两个高优先级的 fp 任务算完浮点结果回传，逐位核对。
3. 时间片轮转：两个 fp 任务同时忙满 3 个 tick，统计忙期间的切换次数。
4. 浮点上下文：每个任务往 d8-d15（硬浮点 ABI 里由被调用者保存的寄存器）写一组自己的图样，
   被打断、阻塞、切换回来之后核对没变。app 任务的图样覆盖整个测试过程。
   先做一个反向自检（故意清零 d8-d15，检查必须报失败），确认这个检查本身是有效的。

退出码：0 通过；1 测试本身失败；2 异常；3 FreeRTOS 断言；4 上面几项自检失败；6 起不来。

## 已知情况

- Windows 上实测一个 tick 是 1.2–4 ms（62.5 MHz 下应为 62500 个计数），应该是 QEMU 投递
  定时器中断有抖动。所以自检不依赖时间精度（按 tick 数而不是毫秒来忙）。`semihost SYS_CLOCK`
  在 Windows 上读数也不可信（10 个 tick 只差 2 ms），不要拿它量时间。
- 没有 MMU/cache（QEMU 不建模），没有 tickless idle。
- newlib 的堆（`malloc`，`_sbrk`）和 FreeRTOS 的堆（`pvPortMalloc`，`heap_4`）是两块，互不相干。
