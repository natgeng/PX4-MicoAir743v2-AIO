# `feat/led-panel` — 外接状态灯板与地面翻正

本分支包含 [TX8 状态灯板](docs/led-panel/README.md)、地面翻正和 BDShot 修复。

> 落地侧翻或倒扣后，用一个**原生飞行模式**接管电机，按当前姿态自动选出高位/低位电机，
> 把机身翻回正立，然后自动切回常规模式。

> **状态**：模式接入、姿态算法、参数体系、状态观测、未解锁出力全部完成。
> **电调换向能力已在实机确认** —— 4/4 电机可反向并立即恢复，见 [测试报告](docs/flip-recovery/TEST-REPORT.md)。
> **驱动层的换向时序尚未接入**，现在刷进去桨能转，但方向只有出厂方向（见第 6 节）。
> **2026-12-06 安全加固**：空中禁止切入翻正模式、任意模式可用遥控上锁、
> 翻正期间禁止改写电调方向/3D、灯板默认不占串口。详见 [第 7 节](#7-本轮安全加固2026-12-06)。

本分支基于 `v1.17.0`，包含 BDShot 修复和 `feat/flip-recovery` 的地面翻正功能。

| 项目 | 值 |
|---|---|
| 基线 | PX4 v1.17.0 `d6f12ad1c4f70ad3230afd7d86e971421e02fef4` |
| 目标硬件 | MicoAir743v2-AIO-35A（target `micoair_h743-v2`，board_id 1179） |
| 新增飞行模式 | `NAVIGATION_STATE_FLIP_RECOVERY = 16`（复用 FREE1 槽位） |
| 触发方式 | **仅上位机**（`vehicle_command` / MAVLink / ROS / `commander mode flip`），遥控路径已移除 |
| 新增参数 | 13 个 `FLIP_*` |
| 详细文档 | [`docs/flip-recovery/README.md`](docs/flip-recovery/README.md) |

---

# 使用说明（必读）

## 1. 编译与刷写

```bash
make micoair_h743-v2_default
```

只刷 app，**不要动 bootloader**。QGC 里选 `.px4` 文件即可。

## 2. 参数配置

### 必须先设的一项

```
param set FLIP_EN 1            # 总开关，0 = 上位机切进模式也不转桨
param save
```

> 翻正模式**不能**再通过 `COM_FLTMODE<n>` 映射到遥控档位（17 已从枚举删除），
> 只能由上位机触发。

### 常用可调参数

| 参数 | 默认 | 范围 | 作用 |
|---|---|---|---|
| **`FLIP_EN`** | 0 | bool | **总开关**。0 时模式可进、状态可见，但不转桨 |
| **`FLIP_THR_HIGH`** | 0.20 | 0.02–0.6 | **高位组油门**。唯一真正决定翻正快慢的参数，从 0.15 起步 |
| **`FLIP_THR_LOW`** | 0.10 | 0–0.6 | **低位组油门**。只负责卸压/减摩擦，正常应明显低于高位 |
| **`FLIP_LOW_MODE`** | 0 | 0–3 | 低位转向调试：`0`=Auto（永远抬）、`1`=强制正转、`2`=强制反转、`3`=关闭 |
| **`FLIP_MODE`** | 0 | 0–1 | 策略：`0`=翻过去（90–180° 抬高位翻过 180°）、`1`=压回去（全程压高位，路径最短） |
| `FLIP_ENTRY_ANG` | 75 | 60–180 | 超过这个倾角才出力 |
| `FLIP_STOP_ANG` | 60 | 0–120 | 低于这个倾角收油，交给重力 |
| `FLIP_EXIT_MODE` | 2 | 0–8 | 翻完自动切回的模式（2 = Position） |
| `FLIP_SLEW` | 0.50 | 0.05–2.0 | 油门上升率（1/s） |
| `FLIP_TIME` | 3.0 | 0.2–5.0 | 总出力时长上限（s） |
| `FLIP_MIN_PROG` | 3.0 | 0–30 | 进度检查阈值（度） |
| `FLIP_PROG_T` | 0.80 | 0.2–2.0 | 多久后开始查进度（s） |
| `FLIP_OUT_DIRECT` | 0 | bool | 1 = 仅在地面翻正模式且满足安全条件时直发 `actuator_motors`，用于台架 |

> `FLIP_RC_CONFIRM`（遥控 aux 二次确认）已随遥控路径一起删除。

## 3. 触发方式

**只支持上位机。** `COM_FLTMODE<n>` 不再接受 17，模式要求里也不再需要 `manual_control`，
模块不订阅任何遥控通道 —— 遥控拨杆不可能误触发，没有遥控器也能翻正。
所有方式最终都落到 `vehicle_status.nav_state = 16`。

### A. QGC / MAVLink

QGC → **MAVLink Console**（部分版本在 "Analyze Tools" 下）→ `commander mode flip`。

或发标准 `MAV_CMD_DO_SET_MODE`（`command = 176`）：`param1 = 1`、`param2 = 12`
（`PX4_CUSTOM_MAIN_MODE_FLIP_RECOVERY`）。

> **QGC 的 "Flight Modes" 页面里没有这个模式** —— 那个页面的列表是 QGC 硬编码的。

### B. ROS2 话题（和发降落一样简单）

```python
from px4_msgs.msg import VehicleCommand

cmd = VehicleCommand()
cmd.timestamp        = int(self.get_clock().now().nanoseconds / 1000)
cmd.command          = VehicleCommand.VEHICLE_CMD_SET_NAV_STATE
cmd.param1           = 16.0      # NAVIGATION_STATE_FLIP_RECOVERY
cmd.target_system    = 1
cmd.target_component = 1
cmd.from_external    = True
self.cmd_pub.publish(cmd)
```

对比发降落只差一行：那边是 `cmd.command = VehicleCommand.VEHICLE_CMD_NAV_LAND`。

> `VEHICLE_CMD_SET_NAV_STATE` 在本分支的值是 `100001`，直接给 `nav_state` 数值，不用换算 `custom_mode` 位域。

### C. 板载命令行

```
commander mode flip
```

## 4. 执行结果回传

翻正结束（成功或失败）后模块持续发布 uORB `flip_recovery_status`。当前默认的 uXRCE-DDS 布局未转发该话题；以下示例需要在 PX4 和上位机都接入同名消息及话题：

```python
from px4_msgs.msg import FlipRecoveryStatus

def status_cb(self, msg):
    if msg.result == FlipRecoveryStatus.RESULT_SUCCESS:
        # 用时 msg.duration_s，结束倾角 msg.tilt_deg
        # 下一步：解锁 / 起飞 / 切回 Position
        pass
    elif msg.result == FlipRecoveryStatus.RESULT_FAILED:
        # msg.reason: 1=TIMEOUT 2=NO_PROGRESS 3=SAFETY_LOST 4=MODE_EXITED 5=ATTITUDE_RESET
        pass
```

`result` 会一直保持到最后一次结果，直到下次开始出力才回到 `RESULT_NONE`，
所以上位机要按**跳变**去重（记住上一次的值），或者用 `session_id` 区分不同的尝试。

## 5. 观测与退出

```
listener flip_recovery_control      # 倾角、zone、掩码、逐路油门
listener flip_recovery_status       # 执行结果、时长、失败原因
flip_recovery status                # 全部内部状态
```

退出：上位机切到其它模式 / 翻完自动切回 `FLIP_EXIT_MODE` / `FLIP_EN=0`。
（遥控拨杆已无法进入本模式，也就无所谓拨回。）

## 6. DShot 出力层

拆成两层：**能不能输出**（软件门控，已完成）、**输出什么方向**（电调能力已实测，换向时序待做）。

### 6.1 已完成：未解锁也允许出力

`MixingOutput` 加了一条与 `actuator_test` 平行的通路，完全绕开 `_functions[]` 的 armed 门控：

```cpp
void MixingOutput::setRecoveryOutputs(bool active, const float outputs[MAX_ACTUATORS]);
```

三个安全条件缺一不可：调用方要求接管 + 确实未解锁 + 没有 kill/lockdown/termination。
默认关闭，对其它机型零影响。

`DShot::handle_flip_recovery()` 订阅 `flip_recovery_control`，把 `control[]` 的**绝对值**喂进去，
并带 200 ms 话题超时兜底（模块挂了就自动放手）。

### 6.2 已确认：电调支持反向（2026-11-19 实机测试）

拆桨、上电、30% 油门短脉冲，读无桨机身的反作用角速度 `zgyro` 判定转向：

| 电机 | 正常方向 | `dshot reverse` 后 | 结论 | 正常转向（俯视） |
|---|---|---|---|---|
| 1 | **+233** | −267 | 可反向 | 逆时针 |
| 2 | **+271** | −328 | 可反向 | 逆时针 |
| 3 | **−349** | +275 | 可反向 | 顺时针 |
| 4 | **−290** | +202 | 可反向 | 顺时针 |

单位 mrad/s，符号即转向。**4/4 通过**，且发命令 20 后立刻恢复。

两个附带结论：

- **电机编号与 PX4 标准 Quad-X 一致**（1/2 同向、3/4 同向且相反），`CA_ROTORn_PX/PY` 的几何映射可信
- **未解锁出力通道在官方固件里本来就存在**：`actuator_test` 给 10% 油门时 `actuator_outputs` 读到 298，
  而 `armed=False`，说明 `setRecoveryOutputs()` 照这条路实现是对的

完整的测量方法、原始波形、两种失败的方法见 [测试报告](docs/flip-recovery/TEST-REPORT.md)。

### 6.3 仍待做：驱动层换向时序

现在 `control[i]` 的**符号被丢弃**了，所有电机都按出厂方向转。要完整翻正还需要：

1. **换向时序** —— DShot 方向命令必须在电机**停转**时发，所以要「停机 → 发命令 → 等电调 → 再给油门」
2. **命令发送** —— 复用 `DShot_cmd_spin_direction_normal(20)` / `reversed(21)`，
   但 `_current_command` 一次只能一个 motor_mask，高/低位两组要分两轮发

详见 [`docs/flip-recovery/README.md` 第 8 节](docs/flip-recovery/README.md)。

### 6.4 你自己怎么复测

**测电调支不支持方向命令**（不需要任何新代码，PX4 原生就有）：

```
dshot reverse -m 1      # 对 Motor1 发命令 21，重复 10 帧
dshot normal  -m 1      # 恢复
dshot normal            # 不带 -m 则四路一起恢复
```

拆桨，执行后对比电机转向。本板 v2-AIO-35A 是 **Bluejay 0.19.2**，已确认支持；
45A 版是 AM32，另外还支持 3D 油门（负油门反转），本板不支持。

**测未解锁出力**（需要本分支固件）：

```
param set FLIP_EN 1
commander mode flip
```

看电机是否在未解锁状态下转起来。这一步**只验证能不能转**，方向还不对。

---

# 7. 本轮安全加固（2026-12-06）

## 7.1 空中禁止切入翻正模式

`mode_req_prevent_arming` 原来只拦**解锁**、不拦**模式切换**。空中切到翻正模式会走：

```
control_mode 对该模式不置任何 flag
  -> ControlAllocator 不再发布 actuator_motors
  -> FunctionMotors::value() 不查新鲜度，沿用最后一帧油门
  => 定油门 + 无姿态控制，且不会自愈
```

修复：`UserModeIntention::change()` 在 armed 时无条件拒绝 `NAVIGATION_STATE_FLIP_RECOVERY`
（四个入口全部汇到这里）；`FlipRecovery::Run()` 发现 armed 仍在本模式立即 `requestExitMode()`。
注意**不能**用 `mode_req_prevent_arming` 判断 —— RTL / Land / Orbit 也带这个标志，空中必须允许切。

## 7.2 任意模式可用遥控上锁（默认开启）

原来 Position / Offboard 空中**不能**用解锁开关上锁（`Commander::disarm()` 要求已落地，
或"手动油门模式 + 遥控"），失控只能靠急停。现在 `COM_DISARM_MAN` 扩成三档，**默认 2**：

| 值 | 行为 |
|---|---|
| 0 | 未落地一律禁止上锁 |
| 1 | 仅 Stabilized / Acro / Manual 允许遥控上锁 |
| **2（默认）** | **任意模式**允许遥控**开关 / 按钮**空中上锁；摇杆手势仍禁止 |

摇杆手势故意不放（Position 下打满偏航 + 油门到底是常见动作）。空中上锁现在会额外打一条
critical 日志 `Disarmed in flight by <原因>`。

> ⚠️ 空中拨解锁开关 = 桨立刻停 = 飞机掉下来。这是有意的应急行为。

## 7.3 飞控"自己上锁"的全部能力（除降落外）

### A. 真正把 `arming_state` 改成 DISARMED 的路径（`Commander::disarm()`）

| 路径 | 触发条件 | 空中可否 | 备注 |
|---|---|---|---|
| `auto_disarm_land` | 落地后 `COM_DISARM_LAND` 秒 | 降落阶段 | — |
| `auto_disarm_preflight` | `COM_DISARM_PRFLT` 秒且**从未起飞** | 否 | — |
| `kill_switch`（forced） | kill 开关/手势，`COM_KILL_DISARM`（默认 5 s）后 | **是** | kill 置位那一刻桨就停了 |
| `lockdown`（forced） | `_actuator_armed.lockdown`（throw launch / HITL） | **是** | 桨立刻停 |
| `failsafe`（forced） | failsafe 状态机选出 `Action::Disarm` | **是** | 见 B 表 |
| RC 开关 / 按钮 | `COM_DISARM_MAN` | **是（本轮默认放开）** | 摇杆手势仍禁止 |
| MAVLink `ARM_DISARM` | `param2 = 21196`（force） | **是** | 原有能力 |
| `commander disarm -f` | force | **是** | 原有能力 |

### B. failsafe 选出 `Action::Disarm` 的来源

| 来源 | 参数 | 默认 | 说明 |
|---|---|---|---|
| 数据链 / GCS 失联 | `NAV_DLL_ACT` | 0 = Disabled | **不要设成 Disarm**：链路抖一下就空中停桨 |
| Offboard 失联 | `COM_OBL_RC_ACT` | 0 = Position | 7 = Disarm，飞 Offboard 时同样别设 |
| 电池不健康（仅 spoolup 窗口） | 硬编码 | — | 解锁后 `COM_SPOOLUP_TIME`（默认 1 s）内，不可延迟 |
| 电调解锁失败（仅 spoolup 窗口） | 硬编码 | — | 同上 |
| 失效检测严重失效（仅起飞早期窗口） | `COM_LKDOWN_TKO`（默认 3 s）+ `COM_SPOOLUP_TIME` | — | 窗口外改为 Terminate |

### C. 不走 disarm 但直接停桨

| 路径 | 说明 |
|---|---|
| `_actuator_armed.kill` | `limitAndUpdateOutputs()` 把所有通道覆盖成 disarmed 值，桨立刻停 |
| `_actuator_armed.lockdown` | 同上 |
| `NAVIGATION_STATE_TERMINATION` | 飞行终止：mixer 输出 failsafe 值 + 触发降落伞 |

**本轮对自动上锁的修改**：只加了"可追溯性"（空中上锁 critical 日志）和"可控性"
（`COM_DISARM_MAN` 默认放开到任意模式），**没有**改动任何自动上锁的触发条件 ——
默认参数下（`NAV_DLL_ACT=0`、`COM_OBL_RC_ACT=0`）飞控不会因为链路或电池问题在空中自己锁桨。

## 7.4 DShot 双向 / 反向核对

**双向 DShot（bdshot）**：`78d168033c` 已复核保留 —— TIM1 CH1-4（PE14/PE13/PE11/PE9）的
`gpio_out` 与 `gpio_in` 都改成内部上拉 + 25 MHz 压摆率，与厂商 `bdshot-fixed` 固件寄存器值
逐位一致（`0x0009144E/4D/4B/49` vs 官方 `0x0008184E/4D/4B/49`）。bdshot **只提供 RPM 回传，
与方向无关**。

**反向**：仍然只有"永久改写电调"这一种（`dshot reverse/normal` + `dshot save`、
`DSHOT_3D_ENABLE`），**运行时按符号换向仍未实现**（`handle_flip_recovery()` 取绝对值）。

**"翻正结束解锁后电机反转"这个 bug 已从根上堵住** —— 翻正期间四层拦截：

| 层 | 拦截 |
|---|---|
| `handle_flip_recovery()` | 进入翻正时作废排队中的 `_current_command` |
| `Run()` 消费 CLI 命令 | 翻正期间拒绝方向 1/2、3D on/off、save |
| `handle_vehicle_commands()` | 翻正期间拒绝 MAVLink `CONFIGURE_ACTUATOR` 的 2/3/4/5，回 `TEMPORARILY_REJECTED` |
| `updateOutputs()` | 翻正期间不发任何命令，也**不做 3D 换算**（3D 会把油门映射到 1049..2047 反转区间） |

> 若你手动执行过 `dshot reverse -m N` + `dshot save -m N`，那是永久写进电调的，
> 必须 `dshot normal -m N` + `dshot save -m N` 改回。方向只能通过串口遥测
> （`dshot telemetry`）读 `Rotation Direction` / `3D Mode`，bdshot 不回报方向。

## 7.5 灯板不影响核心功能

| 措施 | 说明 |
|---|---|
| `LED_EN` 默认 **0** | 不装灯板时模块直接 return，不碰任何串口、不刷错误日志 |
| `LED_SERIAL` 只接受 **7** | 填其它值直接拒绝打开，避免以 `O_RDWR` 抢走 TELEM / GPS 口导致 MAVLink 或 GPS 起不来 |
| TX8 冲突检查 | 其他驱动配置到 TELEM4 时，灯板不打开串口 |
| 串口 `O_NONBLOCK` | 发送缓冲容不下完整帧时，留到下次调度重试 |
| 重连节流 1 s | 打不开也只报一次错，不刷屏 |

要用灯板：`MAV_2_CONFIG=0`（让出 TX8）+ `LED_EN=1` + 重启。

---

# 这个分支改了什么

## 新增

| 文件 | 内容 |
|---|---|
| `msg/FlipRecoveryControl.msg` | 控制请求：`state` / `action` / `zone` / 掩码 / `float32[4] control` / `tilt_deg` |
| `msg/FlipRecoveryStatus.msg` | 执行结果回传：`result` / `reason` / `duration_s` / `mode_active`，给上位机判断何时发下一步 |
| `src/lib/flip_recovery/FlipPlanner.hpp` | 纯逻辑：倾角、选边、方向映射、状态机、逐路油门 |
| `src/modules/flip_recovery/` | 模块骨架 + 13 个参数 + 构建配置 |
| `docs/flip-recovery/` | 完整文档 |

## 修改

| 文件 | 改了什么 | 为什么 |
|---|---|---|
| `msg/versioned/VehicleStatus.msg` | `FREE1=16` → `FLIP_RECOVERY=16` | 复用空闲槽位，`MAX` 保持 31 |
| `commander/px4_custom_mode.h` | 加 `MAIN_MODE_FLIP_RECOVERY`（=12） | MAVLink `custom_mode` 字节 |
| `lib/modes/ui.hpp` | 有效模式位 + 显示名 | 不加位切换被判非法 |
| `ModeUtil/control_mode.cpp` | 该模式所有 flag 保持 false | 让 `control_allocator` 停止发布 `actuator_motors` |
| `ModeUtil/mode_requirements.cpp` | 加 `prevent_arming`；**不要求 manual_control** | 禁止带着翻正模式解锁；无遥控器也能翻正 |
| `Commander.cpp` | `DO_SET_MODE` 分支 + CLI | 所有触发路径的汇聚点 |
| `commander/module.yaml` | **删除** `17: Flip Recovery` | 遥控触发路径移除 |
| `manual_control/ManualControl.cpp` | **删除** `navStateFromParam` 的 `case 17` | 遥控器无法再切到翻正模式 |
| `boards/.../default.px4board` | `CONFIG_MODULES_FLIP_RECOVERY=y` | 编译进固件 |
| `boards/.../rc.board_extras` | 无条件启动模块 | 模式化后必须常驻 |

## 核心原理（三段话）

**选边**：倾斜时贴地的那两路电机，其连线就是翻正转轴。它们力臂≈0，只负责"抬一点"卸掉地面压力；
真正干活的是高位两路，力臂最大。

**方向**：`Normal`（出厂转向）产生的机身受力方向由 `R(2,2)=cos(tilt)` 决定——
正立时朝上，倒扣后朝下。所以只在 90° 处换算一次，其余全部用 `Push::Up/Down` 表达。

**策略**：`FLIP_MODE=0`（默认）在 60–90° 压高位回正、90–180° 抬高位翻过 180°，高位全程 Reversed；
`FLIP_MODE=1` 全程压高位，路径最短但 90° 要换向。

---

# 文档

| 文件 | 内容 |
|---|---|
| [`docs/flip-recovery/README.md`](docs/flip-recovery/README.md) | 完整实现说明：架构、数据流、算法推导、逐文件改动、调试流程 |
| [`docs/flip-recovery/TEST-REPORT.md`](docs/flip-recovery/TEST-REPORT.md) | 电调换向能力实测报告：测量方法、四路数据、未验证项 |
| [`docs/led-panel/README.md`](docs/led-panel/README.md) | 状态灯板（TX8 + CH32V003）：接线、参数、拨杆配置、灯语、串口协议 |
| [`docs/flip-recovery/IMPLEMENTATION.md`](docs/flip-recovery/IMPLEMENTATION.md) | 演进记录（每次设计变更与纠错） |

---

# 刷写注意

两个分支都可以只刷 app，bootloader 不动。QGC 刷 `.px4` 文件即可，
MAVLink 刷写不会覆盖 bootloader，也不会丢电调校准。
