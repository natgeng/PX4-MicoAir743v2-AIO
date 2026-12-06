# 状态灯板 led_panel

> 把 MicoAir743v2-AIO-35A 的 **TX8** 当成状态灯总线，驱动一块 CH32V003 的 7 颗红蓝双色灯板。
> PX4 只决定「显示什么」，动画节奏全部在 MCU 本地跑 —— 链路不参与时序，断了也不会乱闪。

---

# 一、接线

| 飞控 TX8 焊盘 | 灯板 | 说明 |
|---|---|---|
| TX8（UART8_TX，**PE1**） | `UART_RX`（**PC1**） | 只发不收，单向即可 |
| 5V | `+5V` | 灯板工作电压 5 V（MCU VDD 也是 5 V） |
| GND | `GND` | **必须共地** |

**不需要电平转换。** CH32V003 的 VIH 公式是 `0.22×(VDD-2.7)+1.55`，
VDD = 5 V 时 **VIH ≈ 2.06 V**，而 H743 的 3.3 V TX 远超这个门限；
PC1 本身还是 **FT（5 V 耐受）** 引脚。

> 灯板只接 RX，所以不用接飞控的 RX8。反过来接了也不会烧，只是没用。

---

# 二、参数

| 参数 | 默认 | 说明 |
|---|---|---|
| `LED_EN` | 1 | 总开关。置 0 会关闭串口，把 TX8 还给 MAVLink |
| `LED_SERIAL` | **7** | 0..7 对应 `/dev/ttyS0..7`。TX8 = UART8 = **ttyS7** |
| `LED_RC_CH` | 0 | 0 = 不用拨杆（走 `LED_MODE`）；1..6 = 用 aux1..aux6 |
| `LED_MODE` | 7 | 拨杆关闭时的固定模式 |
| `LED_POS_HI` | **1** | 拨杆**上**：默认红常亮 |
| `LED_POS_MID` | **7** | 拨杆**中**：默认一般模式 |
| `LED_POS_LO` | **2** | 拨杆**下**：默认蓝常亮 |
| `LED_SELFTEST` | 1 | 上电先红灯 0.3 s，再扫灯，然后交给拨杆 |

**模式号取值（`LED_MODE` / `LED_POS_*` 共用）**

| 值 | 效果 |
|---|---|
| 0 | 关闭 |
| 1 | 红常亮（纯静态，无频闪） |
| 2 | 蓝常亮（纯静态，无频闪） |
| 3 | 警灯·左右对分 |
| 4 | 警灯·全闪 |
| 5 | 警灯·双闪（wig-wag） |
| 6 | 通道自检（逐颗逐色点，用来查坏灯） |
| 7 | 一般模式（显示无人机状态） |

**要换成警灯**：把 `LED_POS_HI` 改成 3/4/5 即可，红常亮就被替换掉了；低位同理。
想两个端点都是警灯、只留中间显示状态，就把 `LED_POS_HI = 3`、`LED_POS_LO = 4`。

---

# 三、QGC 配置（三档拨杆）

**第一步：给灯板指定通道**

1. 齿轮 → **Parameters**，搜索 `LED_RC_CH`
2. 设成你要用的 aux 通道（比如遥控器第 7 通道 → `LED_RC_CH = 5` 表示 aux5，按实际映射填）
3. Save

**第二步：确认三档方向**

拨杆在高/中/低时，`manual_control_setpoint` 里对应 aux 的值分别是 `> 0.33` / 中间 / `< -0.33`。
如果不确定哪个 aux 对应哪个物理开关，在 MAVLink Console 里看：

```
listener manual_control_setpoint -n 1
```

拨动开关，看 `aux1..aux6` 哪一个在变。

**第三步：设三档的模式**

```
LED_POS_HI  = 1     # 上：红常亮
LED_POS_MID = 7     # 中：一般模式
LED_POS_LO  = 2     # 下：蓝常亮
```

拨杆切过去立刻生效，不需要重启。

**第四步（重要）：先释放 TX8**

TX8（UART8）出厂默认被 MAVLink 实例 2 占用（`rc.board_defaults` 里 `MAV_2_CONFIG = 104`）。
不释放的话模块打不开串口，日志会报：

```
[led_panel] open /dev/ttyS7 failed (16). TX8 is UART8; if MAVLink still owns it set MAV_2_CONFIG=0
```

```
param set MAV_2_CONFIG 0
```

设完重启飞控（MAVLink 实例只在启动时按参数创建）。如果你还要用 TX8 跑 MAVLink，
就改用别的串口给灯板（`LED_SERIAL` 改 0..6）。

---

# 四、一般模式（模式 7）显示什么

| 阶段 | 灯板表现 | 触发条件 |
|---|---|---|
| 启动 | 7 颗全红 | 上电 / 切进模式 7 的头 0.3 s |
| 自检 | 中心红；外圈 2→3→4→5→6→7 **依次变蓝并保持** | 启动后 0.3..1.7 s |
| 允许解锁 | 中心红常亮；外圈蓝**呼吸**（2.4 s 一周期） | `pre_flight_checks_pass = true` 且未解锁 |
| 已解锁 | 中心由红变蓝；外圈继续蓝呼吸 | `arming_state == ARMED` |
| 禁止解锁 | 外圈红常亮；中心红**闪 N 下** | `pre_flight_checks_pass = false` |

**灯语：中心红闪几下 = 什么原因**

| 闪几下 | 原因 | 先去查 |
|---|---|---|
| 1 | 无遥控信号 | 接收机对频、`manual_control_setpoint.valid` |
| 2 | 电池未接 / 电压告警 | 电池、`BAT1_*`、`battery_status.warning` |
| 3 | 姿态或航向未对准 | 静止陀螺校准、磁罗盘、`cs_tilt_align` |
| 9 | 其它（多数检查未过） | QGC → Arming Checks 页 |

> 原因码是**尽力而为**的优先级判定，不是 PX4 官方分类。真要精确定位，还是看 QGC 的 Arming Checks。

**节奏上限**：一般模式里最快的动作是灯语的 400 ms 亮 / 300 ms 灭（约 1.4 Hz），
不存在高频闪烁。红常亮、蓝常亮是纯静态 GPIO（占空比恒 100%，ISR 完全不动引脚），
**物理上不可能有频闪**；呼吸是 200 Hz 软件 PWM，周期 2.4 s，肉眼为连续渐变。

---

# 五、串口协议

115200 8N1，飞控只发，灯板只收。

```
A5 5A | CMD | LEN | DATA[LEN] | SUM
SUM = (CMD + LEN + DATA[0..LEN-1]) & 0xFF
```

| CMD | 含义 | DATA |
|---|---|---|
| `0x01` | 设置模式 | `DATA[0]` = 0..7 |
| `0x02` | 设置一般模式的子状态 | `DATA[0]` = 0..4，`DATA[1]` = 原因码 |

| 子状态 | 含义 |
|---|---|
| 0 | 启动（全红） |
| 1 | 自检（外圈依次变蓝） |
| 2 | 允许解锁（外圈蓝呼吸 + 中心红） |
| 3 | 已解锁（全蓝） |
| 4 | 禁止解锁（灯语） |

**发送策略**：状态变化时立刻发；状态不变时每 **2 s** 重发一帧模式，
灯板 3 s 收不到任何二进制帧就退回红常亮（失联兜底）。

---

# 六、调试

```
led_panel status
```

输出串口、参数、最后发出去的模式/子状态/原因码、累计帧数与错误数。

看车辆状态对不对：

```
listener vehicle_status -n 1
listener estimator_status_flags -n 1
listener battery_status -n 1
```

不放飞控、只用 USB-TTL 测灯板：发单字节 ASCII `'0'`..`'7'` 即可切模式
（这条路径不启动失联看门狗）。

---

# 七、已知限制

| 项 | 说明 |
|---|---|
| 只发不收 | 灯板没有回传，PX4 无法确认帧是否被灯板收到（单向协议） |
| 原因码粗粒度 | 只区分遥控/电池/姿态/其它四类 |
| 飞控死机时 | 灯板 3 s 后自动退回红常亮，不会停在呼吸状态 |
| 未编译验证 | 本机没有 RISC-V 工具链，CH32V003 固件需在 MounRiver Studio 里 Build 一次 |

---

# 八、改动清单

**PX4 侧（新增）**

| 文件 | 内容 |
|---|---|
| `src/modules/led_panel/LedPanel.cpp` / `.hpp` | 状态判决 + 串口收发 + 心跳 |
| `src/modules/led_panel/led_panel_params.c` | 8 个 `LED_*` 参数 |
| `src/modules/led_panel/CMakeLists.txt` / `Kconfig` | 构建与 `MODULES_LED_PANEL` 开关 |

**PX4 侧（修改）**

| 文件 | 改了什么 |
|---|---|
| `boards/micoair/h743-v2/default.px4board` | `CONFIG_MODULES_LED_PANEL=y` |
| `boards/micoair/h743-v2/init/rc.board_extras` | 加 `led_panel start` |

**灯板侧**

| 文件 | 内容 |
|---|---|
| `firmware/main.c` | 新增模式 7、20 kHz 软件 PWM、呼吸、自检、灯语、失联兜底 |
| `firmware/main.c.orig` | 改动前的原固件备份 |
| `firmware/README.md` | 协议与模式表更新 |
