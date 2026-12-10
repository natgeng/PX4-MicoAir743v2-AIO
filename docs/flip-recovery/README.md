# 侧翻自动纠正 flip_recovery

> PX4 v1.17.0 · MicoAir743v2-AIO-35A
> 一个原生飞行模式：落地侧翻或倒扣后，按当前姿态自动选出高位/低位电机，把机身翻回正立。

**当前状态**：模式接入、姿态算法、参数体系、状态观测全部完成，可直接编译刷写并验证。
**电调换向能力已实机确认**（4/4 电机可反向，见 [测试报告](TEST-REPORT.md)）；
**驱动层换向时序尚未接入**（见第 8 节），所以现在刷进去桨能转，但方向只有出厂方向。

---

# 使用说明（必读）

## 1. 先满足前置条件

| 条件 | 要求 |
|---|---|
| 机架 | Quad-X（4 电机），`CA_ROTOR_COUNT = 4` |
| 电调 | 支持 DShot，且能执行**方向命令 20/21**。本板 v2-AIO-35A 是 Bluejay 0.19.2，官方把命令 21 归为 turtle mode 功能，支持；45A 版是 AM32，另外还支持 3D 油门 |
| 姿态估计 | EKF2 正常输出 `vehicle_attitude`（静止时即可，不需要 GPS） |
| 遥控 | **不需要**。遥控触发路径已移除，模块不读任何遥控通道 |
| 机身状态 | **未解锁**、**已落地** |

## 2. 编译与刷写

```bash
make micoair_h743-v2_default
```

刷写时只刷 app，**不要动 bootloader**：

```
QGC → 固件设置 → 选择 .px4 文件 → 勾选 "仅刷写飞控固件"
或
px4 upload --port /dev/ttyACM0 build/micoair_h743-v2_default/micoair_h743-v2_default.px4
```

## 3. 参数配置

### 必须先设的一项

```
param set FLIP_EN 1            # 总开关，0 = 上位机切进模式也不转桨
param save
```

> 翻正模式**不能**通过 `COM_FLTMODE<n>` 映射到遥控档位（17 这个取值已从枚举里删除），
> 只能由上位机发 `vehicle_command` / MAVLink / ROS 触发。

### 常用可调参数

| 参数 | 默认 | 范围 | 作用 |
|---|---|---|---|
| **`FLIP_EN`** | 0 | bool | **总开关**。0 时模式可进、状态可见，但不转桨 |
| **`FLIP_THR_HIGH`** | 0.20 | 0.02–0.6 | **高位组油门**。唯一真正决定翻正快慢的参数，从 0.15 起步 |
| **`FLIP_THR_LOW`** | 0.10 | 0–0.6 | **低位组油门**。只负责卸压/减摩擦，正常应明显低于高位 |
| **`FLIP_LOW_MODE`** | 0 | 0–3 | 低位转向调试：`0`=Auto（永远抬）、`1`=强制正转、`2`=强制反转、`3`=关闭 |
| **`FLIP_MODE`** | 0 | 0–1 | 翻正策略：`0`=翻过去（90–180° 抬高位翻过 180°）、`1`=压回去（全程压高位，路径最短） |
| `FLIP_ENTRY_ANG` | 75 | 60–180 | 超过这个倾角才出力 |
| `FLIP_STOP_ANG` | 60 | 0–120 | 低于这个倾角收油，交给重力 |
| `FLIP_EXIT_MODE` | 2 | 0–8 | 翻完自动切回的模式（2 = Position） |
| `FLIP_SLEW` | 0.50 | 0.05–2.0 | 油门上升率（1/s），越小越温和 |
| `FLIP_TIME` | 3.0 | 0.2–5.0 | 总出力时长上限（s） |
| `FLIP_MIN_PROG` | 3.0 | 0–30 | 进度检查阈值（度） |
| `FLIP_PROG_T` | 0.80 | 0.2–2.0 | 多久后开始查进度（s） |
| `FLIP_OUT_DIRECT` | 0 | bool | 1 = 台架直发 `actuator_motors` |

> `FLIP_RC_CONFIRM`（遥控 aux 二次确认）已随遥控路径一起删除。

### 典型配置组合

```
# 保守起步（推荐第一次）
param set FLIP_THR_HIGH 0.15
param set FLIP_THR_LOW  0.08
param set FLIP_LOW_MODE 0
param set FLIP_MODE     0

# 只让高位转，验证选边
param set FLIP_LOW_MODE 3

# 怀疑低位在拖后腿
param set FLIP_LOW_MODE 1     # 强制正转，看是不是翻不动
param set FLIP_LOW_MODE 2     # 强制反转
```

## 4. 触发方式

**只支持上位机触发。遥控器路径已彻底移除**：`COM_FLTMODE<n>` 不再接受 17，
模式要求里也不再需要 `manual_control`，模块不订阅、不读取任何遥控通道，
所以遥控拨杆不可能误触发，没有遥控器也能翻正。

所有方式最终都落到 `vehicle_status.nav_state = 16 (NAVIGATION_STATE_FLIP_RECOVERY)`。

### 方式 A：QGC / MAVLink（不用写代码）

QGC → **MAVLink Console**（部分版本在 "Analyze Tools" 下）→ 输入：

```
commander mode flip
```

或者从地面站发标准 `MAV_CMD_DO_SET_MODE`（`command = 176`）：
`param1 = 1`（custom mode enabled）、`param2 = 12`（`PX4_CUSTOM_MAIN_MODE_FLIP_RECOVERY`）。

> **QGC 的 "Flight Modes" 页面里没有这个模式** —— 那个页面的模式列表是 QGC 硬编码的，
> 只包含 PX4 标准模式。翻正模式刻意不出现在遥控模式槽位里。

### 方式 B：ROS2 话题（上位机自动流程，推荐）

和发"降落"完全同一个套路 —— 都往 `VehicleCommand` 里填 `command`，本功能只多一个 `param1`：

```python
from px4_msgs.msg import VehicleCommand

# 对照：发降落
cmd.command = VehicleCommand.VEHICLE_CMD_NAV_LAND

# 本功能：发翻正
cmd.command = VehicleCommand.VEHICLE_CMD_SET_NAV_STATE
cmd.param1  = 16.0       # NAVIGATION_STATE_FLIP_RECOVERY
```

完整一帧：

```python
cmd = VehicleCommand()
cmd.timestamp        = int(self.get_clock().now().nanoseconds / 1000)
cmd.command          = VehicleCommand.VEHICLE_CMD_SET_NAV_STATE
cmd.param1           = 16.0
cmd.target_system    = 1
cmd.target_component = 1
cmd.from_external    = True
self.cmd_pub.publish(cmd)
```

> `VEHICLE_CMD_SET_NAV_STATE` 在本分支的值为 `100001`，直接给 `nav_state` 数值，
> 不用换算 `custom_mode` 位域。
> 想用标准写法也行：`command = 176`（DO_SET_MODE）+ `param1 = 1` + `param2 = 12`。

### 方式 C：板载命令行

```
commander mode flip
```

只用于台架调试，或没接 QGC 时通过串口 / nsh 输入。

## 5. 执行结果回传（给上位机）

翻正结束后模块会持续发布 uORB `flip_recovery_status`，可在板上用 `listener flip_recovery_status` 查看。
默认的 uXRCE-DDS 布局未转发该话题；下方 ROS 2 示例需要在 PX4 和上位机都接入同名消息及话题。

```
uint8 state        # IDLE / RAMP / HOLD / COAST / DONE / FAILED
uint8 result       # NONE / SUCCESS / FAILED
uint8 reason       # TIMEOUT / NO_PROGRESS / SAFETY_LOST / MODE_EXITED / ATTITUDE_RESET
float32 tilt_deg   # 结束时的倾角
float32 duration_s # 从开始出力到结束的时长
bool mode_active   # 是否仍停留在翻正模式（判断有没有自动切回）
```

### 上位机用法

```python
from px4_msgs.msg import FlipRecoveryStatus

def status_cb(self, msg):
    if msg.result == FlipRecoveryStatus.RESULT_NONE:
        return                                    # 还在跑，什么都不做

    if msg.result == FlipRecoveryStatus.RESULT_SUCCESS:
        self.get_logger().info(f"翻正完成，用时 {msg.duration_s:.2f}s，倾角 {msg.tilt_deg:.1f}")
        # 下一步：解锁 / 起飞 / 切回 Position

    elif msg.result == FlipRecoveryStatus.RESULT_FAILED:
        self.get_logger().warn(f"翻正失败，原因码 {msg.reason}")
        # 下一步：重试（需先切出模式再切回）/ 上报
```

**去重**：`result` 一旦变成 SUCCESS / FAILED 就会一直保持，直到下一次开始出力才回到 NONE。
所以上位机要记住上一次的 `result`，只在**跳变**时动作：

```python
if msg.result != self.last_result and msg.result != FlipRecoveryStatus.RESULT_NONE:
    self.on_flip_finished(msg)
self.last_result = msg.result
```

或者用 `session_id` 区分不同的尝试。

### 失败原因码

| reason | 含义 | 常见处理 |
|---|---|---|
| `1 TIMEOUT` | 出力超过 `FLIP_TIME` | 调大 `FLIP_TIME` 或 `FLIP_THR_HIGH` |
| `2 NO_PROGRESS` | 进度检查没通过（选错边 / 方向反 / 推力不足） | 检查 `FLIP_LOW_MODE`、加大 `FLIP_THR_HIGH` |
| `3 SAFETY_LOST` | 解锁、离地、遥控丢失、`FLIP_EN=0` | 检查现场条件 |
| `4 MODE_EXITED` | 中途被切出模式 | 正常现象，下次重新进 |
| `5 ATTITUDE_RESET` | 姿态估计被重置 | 检查 EKF2 |

## 6. 退出

| 方式 | 结果 |
|---|---|
| 拨杆拨回 / 在 QGC 切到任意其它模式 | 下一周期立即收油 |
| 翻正完成或失败 | 自动切回 `FLIP_EXIT_MODE`（默认 Position） |
| `param set FLIP_EN 0` | 立即停 |

## 7. 观测

```
listener flip_recovery_control      # 倾角、zone、掩码、逐路油门
listener flip_recovery_status       # 执行结果、时长、失败原因
flip_recovery status                # 一次打印全部内部状态
```

正常会看到：

```
flip state 1: ramping up (tilt 121.3)
flip zone 2 (tilt 121): HIGH(m0c) reversed @ 0.20 [lifts] | LOW(m03) reversed @ 0.10
flip state 3: tilt below stop angle, gravity takes over
flip done, switching back to mode 2
```

## 8. 安全约束（已内置，不需要你配）

| 约束 | 实现 |
|---|---|
| 该模式下**禁止解锁** | `mode_req_prevent_arming` |
| **空中禁止切入本模式** | `UserModeIntention::change()` 在 armed 时无条件拒绝（RC / MAVLink / ROS / CLI 四个入口都被拦） |
| 只在未解锁时出力 | `_safe` 里检查 `!armed`；armed 时立即请求退出模式 |
| 必须已落地 | `vehicle_land_detected.landed` |
| 出力超时保护 | `FLIP_TIME`，默认 3 s |
| 方向配反自动停 | `FLIP_PROG_T` 内倾角没减小就 `Failed` |
| 本次失败后必须退出模式才能重试 | `_rearm_needed` |
| 姿态被重置（切换估计器）立即放弃 | `quat_reset_counter` 变化检测 |
| 翻正期间禁止改写电调方向 / 3D / 存盘 | `DShot::isPersistentCommand()` + `updateOutputs()` 双重拦截（见第 9 节） |

# 实现原理

## 1. 它是什么

| 是 | 不是 |
|---|---|
| 一个正式的 `nav_state`，和 Position/Acro 平级 | 一个独立后台进程（没有模式时不参与控制） |
| 只在未解锁 + 已落地时出力 | 飞行中的姿态保护 |
| 靠两路电机推力差的**力矩**翻正 | 靠反扭矩（yaw）翻正 |
| 翻完自动切回常规模式 | 翻完留在原地等指令 |

进入该模式后，`vehicle_control_mode` 里所有 `flag_control_*` 都是 `false`，
`flight_mode_manager`、`mc_att_control`、`mc_pos_control` 全部不启动，
`control_allocator` 也不再发布 `actuator_motors`——执行器写入权完整地让给了本模块。

## 2. 架构

```
src/modules/flip_recovery/              ← 模块外壳：uORB 订阅/发布、安全判定、参数
        │
        ▼
src/lib/flip_recovery/FlipPlanner.hpp   ← 纯逻辑：姿态数学、选边、方向映射、状态机
```

拆成两层的理由：算法不依赖 uORB，可以脱离飞控跑数值验证。
调度用 `ScheduledWorkItem` 挂在 `lp_default` 工作队列，20 ms 周期，不占独立线程。

## 3. 数据流

```
BMI088 / BMI270（SPI, 1 kHz）
   │
   ▼
sensors ── 校准、温补、低通
   │
   ▼
vehicle_imu ── 多 IMU 聚合、时间对齐
   │
   ├─► EKF2 ── 陀螺积分预测 + 加速度计重力观测 + 磁力计航向
   │      └─► vehicle_attitude.q（四元数，机体系 → NED）
   │
   └─► vehicle_angular_velocity
   │
   ▼
flip_recovery（20 ms）
   │
   ▼
flip_recovery_control（逐路带符号油门）
   │
   ▼
DShot 驱动（待实现）→ 电调 → 电机
```

**为什么不用原始加速度计直接算倾角**：翻正时机身在转、有振动，`atan2` 出来会抖十几度。
EKF2 已融合陀螺和加速度，输出平滑且延迟只有 5~10 ms。

## 4. 算法

### 4.1 倾角：为什么用 `R(2,2)`

```cpp
alignment = Dcmf(q)(2, 2);          // 机体 +Z 在世界天向上的投影
tilt      = acos(constrain(alignment, -1, 1));
```

| 姿态 | `R(2,2)` | `tilt` |
|---|---|---|
| 正立 | `+1` | 0° |
| 侧躺 | `0` | 90° |
| 完全倒扣 | `−1` | 180° |

不用欧拉角的三个理由：

1. **无万向锁** —— pitch = ±90° 时 roll 无定义，而 90° 恰好是分界点
2. **无组合歧义** —— `pitch=90° + roll=90°` 的总倾角不是 127°
3. **一次三角运算**，对 0°/180° 数值稳定

### 4.2 选边：高位与低位

```cpp
h[i] = R(2,0) * px[i] + R(2,1) * py[i];    // 电机相对重心的世界竖直高度
```

`px/py` 来自 PX4 自己的 `CA_ROTORn_PX/PY`，所以**电机号天然与 PX4 一致**，不需要另建映射表。

按 `h` 排序，最小的两路 = **低位组**，剩下 = **高位组**。

**低位组的连线就是翻正转轴**（机身倾斜时贴地的那条棱）：

```
        高位组（离转轴最远，力臂最大）
       ●───────────●
       │           │
       │     CG    │
       ●───────────●
     ═════════════════════   ← 地面
        低位组（就在转轴上，力臂 ≈ 0）
```

| 组 | 力臂 | 职责 |
|---|---|---|
| **高位** | 最大 | 唯一产生翻正力矩，全额油门 |
| **低位** | ≈ 0 | 只负责"抬一点"，卸掉地面正压力、减小绕轴摩擦 |

**低位为什么不能压**：压下去 → 正压力增大 → 摩擦锁住转轴 → 高位转不动。

### 4.3 方向映射：三个概念必须分清

| 概念 | 含义 | 参照系 |
|---|---|---|
| **桨对空气** | 螺旋桨把空气往哪甩 | 机体 ±Z |
| **机身受力 `Push`** | 空气对机身的反作用力，永远与"桨对空气"相反 | 世界系 |
| **电机转向** | `Normal` 出厂 / `Reversed` 反着转 | 机体系 |

`Normal` 的定义基准：正常飞行（tilt=0）时桨朝下甩空气 → 机身获得向上的升力。

| 倾角 | `R(2,2)` | 机体 −Z 指向 | `Normal` 桨对空气 | `Normal` 机身受力 |
|---|---|---|---|---|
| 60–90° | `> 0` | 朝下偏侧 | 朝下 | **朝上** |
| 90–180° | `< 0` | 朝上偏侧 | **朝上** | **朝下** |

代码里只用一行统一换算，绝不手写区间 `if/else`：

```cpp
const bool normal_is_up = (R(2, 2) > 0.f);
const bool high_normal  = ((high_push == Push::Up) == normal_is_up);
```

### 4.4 两种策略

**策略 A「翻过去」`FLIP_MODE=0`（默认）**

| 倾角 | 高位目标 | 高位电机 | 低位目标 | 低位电机 | 效果 |
|---|---|---|---|---|---|
| 60–90° | `Push::Down`（压） | Reversed | `Push::Up`（抬） | Normal | tilt 减小，回正 |
| 90–180° | `Push::Up`（抬） | Reversed | `Push::Up`（抬） | Reversed | tilt 增大，翻过 180° |

高位全程 Reversed，只有低位在 90° 换向。

**策略 B「压回去」`FLIP_MODE=1`**

| 倾角 | 高位 | 低位 | 效果 |
|---|---|---|---|
| 60–180° | `Push::Down` | `Push::Up` | 始终朝 0° 拉 |

代价：90–120° 段策略 A 要转 240–270°，策略 B 只要 90–120°；但策略 B 高位要在 90° 换向。

### 4.5 状态机

```
        ┌───────────────────────────────────────────────┐
   Idle ─┤ mode_active && safe && enabled && tilt≥entry  │
        ▼                                               │
      Ramp ──(油门到目标)──► Hold ──(tilt≤stop)──► Coast ──(稳定/1.5s)──► Done
        │                     │                                          │
        │                     └─(超时 / 无进度)──► Failed                │
        └─(安全丢失 / 模式退出)──────────────────► Failed                 │
                                                                         │
   Done / Failed 置 _rearm_needed，必须退出模式再进才能重试 ◄──────────────┘
```

三个退出条件：

| 条件 | 判据 | 作用 |
|---|---|---|
| 成功收油 | `tilt ≤ FLIP_STOP_ANG` | 已经足够正，交给重力 |
| 超时 | 出力 > `FLIP_TIME` | 电机/电调过热保护 |
| 无进度 | `FLIP_PROG_T` 内倾角减少 < `FLIP_MIN_PROG` | 抓"选错边/方向配反/推力不够" |

第三条最关键：如果电机方向配反，倾角会**变大**，0.8 s 内就能发现并停机。

### 4.6 油门

```cpp
thr_high = min(FLIP_THR_HIGH, 0.60);
thr_low  = low_enabled ? min(FLIP_THR_LOW, 0.60) : 0;
_thr     = min(max(thr_high, thr_low), _thr + FLIP_SLEW * dt);   // 斜坡
control[i] = ±min(_thr, 该组目标油门);
```

- **斜坡**默认 0.5/s，0.4 s 到顶，避免电流尖峰
- **硬上限 0.60** 写死在 `HARD_MAX_THROTTLE`，参数填再大也超不过
- `_thr` 是全局进度，每组取 `min(_thr, 自己的目标)`

**为什么必须逐路输出**：90–180° 段高位和低位同为 Reversed，但油门不同（0.20 vs 0.10），
两个标量（"正转组油门/反转组油门"）表达不了，所以消息里是 `float32[4] control`。

---

# 代码改动清单

## 新增

| 文件 | 内容 |
|---|---|
| `msg/FlipRecoveryControl.msg` | 控制请求：`state` / `action` / `zone` / `fwd_mask` / `rev_mask` / `float32[4] control` / `tilt_deg` |
| `msg/FlipRecoveryStatus.msg` | 执行结果回传：`result`（SUCCESS/FAILED）/ `reason`（5 种失败原因）/ `duration_s` / `mode_active` |
| `src/lib/flip_recovery/FlipPlanner.hpp` | 纯逻辑：倾角、选边、方向映射、状态机、逐路油门 |
| `src/modules/flip_recovery/FlipRecovery.hpp` | 模块类：订阅/发布、参数声明 |
| `src/modules/flip_recovery/FlipRecovery.cpp` | 主循环：取数 → 安全判定 → 调规划器 → 发布 → 收尾切模式 |
| `src/modules/flip_recovery/flip_recovery_params.c` | 13 个 `FLIP_*` 参数（`FLIP_RC_CONFIRM` 已删除） |
| `src/modules/flip_recovery/CMakeLists.txt` / `Kconfig` | 构建与 `MODULES_FLIP_RECOVERY` 开关 |

## 修改

| 文件 | 改了什么 | 为什么 |
|---|---|---|
| `msg/versioned/VehicleStatus.msg` | `NAVIGATION_STATE_FREE1=16` → `NAVIGATION_STATE_FLIP_RECOVERY=16` | 复用空闲槽位，`MAX` 保持 31，位掩码/ROS2 消息/外部工具零影响 |
| `msg/CMakeLists.txt` | 注册 `FlipRecoveryControl.msg` 和 `FlipRecoveryStatus.msg` | 不注册就不生成头文件 |
| `src/modules/commander/px4_custom_mode.h` | 加 `PX4_CUSTOM_MAIN_MODE_FLIP_RECOVERY`（=12）；`get_px4_custom_mode()` 加反查 | MAVLink 的 `custom_mode` 字节需要它；反查用于心跳上报 |
| `src/lib/modes/ui.hpp` | `getValidNavStates()` 加位；`nav_state_names[16]` = "Flip Recovery" | 不加位 → 拨杆切换被判非法；不改名 → OSD 显示 `16: UNUSED2` |
| `ModeUtil/control_mode.cpp` | 该模式 case 内**所有 flag 保持 false** | `ControlAllocator` 用 `flag_control_allocation_enabled` 决定是否发布 `actuator_motors`，留 false 就等于让位 |
| `ModeUtil/mode_requirements.cpp` | attitude + angular_velocity + **prevent_arming**（**不要求 manual_control**） | 前两条保证算法有输入；最后一条保证不能带着翻正模式解锁；不要求遥控 → 无遥控器也能翻正 |
| `Commander.cpp` | `DO_SET_MODE` 解析分支；CLI `commander mode flip`；usage 文本 | 所有上位机路径和自动切回都汇到这个 switch |
| `commander/module.yaml` | **已删除** `COM_FLTMODE` 的 `17: Flip Recovery` | 遥控触发路径移除，QGC 下拉里不再出现 |
| `manual_control/ManualControl.cpp` | **已删除** `navStateFromParam` 的 `case 17` | 遥控器无法再切到翻正模式 |
| `boards/.../default.px4board` | `CONFIG_MODULES_FLIP_RECOVERY=y` | 编译进固件 |
| `boards/.../init/rc.board_extras` | 改为无条件 `flip_recovery start` | 模式化后必须常驻，否则改参数要重启飞控才能用 |

### 让它"让位"的关键链路

```
Commander::updateControlMode() 先 _vehicle_control_mode = {}
  → control_mode.cpp 的 FLIP_RECOVERY case 不设任何 flag
  → ControlAllocator.cpp:372  _publish_controls = flag_control_allocation_enabled → false
  → ControlAllocator::publish_actuator_controls() 开头 if (!_publish_controls) return;
  → 分配器停止发布 actuator_motors，写入权归 flip_recovery
```

---

# 调试流程（拆桨）

1. **只观测**：`FLIP_EN=0`，`commander mode flip`，`listener flip_recovery_control` 看 `tilt_deg / zone / masks`。
   摆 80°、120°、180°，确认低位掩码选对。
2. **验模式链路**：拨杆切进切出，`listener vehicle_status` 看 `nav_state` 是否变 16。再试 CLI 和 MAVLink。
3. **验禁止解锁**：停在翻正模式，`commander arm` 应被拒，提示 "mode not suitable for arming"。
4. **验让位**：`listener actuator_motors`，翻正模式下应无新数据；切回 Position 恢复。
5. **单组转桨**：`FLIP_EN=1`、`FLIP_LOW_MODE=3`（只高位）、`FLIP_THR_HIGH=0.10`，垫软物摆 80°。
6. **加低位**：`FLIP_LOW_MODE=0`、`FLIP_THR_LOW=0.05`。
7. **对照**：`FLIP_LOW_MODE=1/2` 看低位正转/反转哪个更顺。
8. **带桨低推力**：`FLIP_THR_HIGH=0.15`、`FLIP_THR_LOW=0.08`，连续 10 次查温度。

---

# 8. DShot 出力层

拆成两层：**能不能输出**（软件门控）和**输出什么方向**（电调能力）。

## 8.1 已完成：未解锁也允许出力

PX4 原本在 `MixingOutput` 里有三道门把未解锁时的输出全部抹成 0：

```cpp
// 1. 值被抹成 NaN
if (_armed.armed || (_armed.prearmed && _functions[i]->allowPrearmControl())) {
    outputs[i] = _functions[i]->value(...);
} else {
    outputs[i] = NAN;
}

// 2. 油门标志只有两种情况下为 true
_throttle_armed = (_armed.armed && !_armed.lockdown) || _armed.in_esc_calibration_mode;

// 3. 状态机强制归零
case OutputLimitState::OFF:
    for (int i = 0; i < num_channels; i++) {
        _current_output_value[i] = _disarmed_value[i];
    }
```

现在加了一条与 `actuator_test` **平行**的通路，完全绕开 `_functions[]`：

```cpp
void MixingOutput::setRecoveryOutputs(bool active, const float outputs[MAX_ACTUATORS]);

// update() 里，_actuator_test.update() 之后
if (_recovery_active && !_armed.armed && !_armed.kill
    && !_armed.lockdown && !_armed.termination) {
    _reversible_mask = 0;      // 不走 3D 编码

    for (int i = 0; i < _max_num_outputs; ++i) {
        const float value = _recovery_outputs[i];
        _current_output_value[i] = (PX4_ISFINITE(value) && value > 0.f)
                                   ? output_limit_calc_single(i, value)
                                   : _disarmed_value[i];
    }

    if (_interface.updateOutputs(_current_output_value, _max_num_outputs, has_updates)) {
        ... 发布 actuator_outputs ...
    }

    return true;
}
```

三个安全条件缺一不可：**调用方要求接管** + **确实未解锁** + **没有 kill/lockdown/termination**。
默认 `_recovery_active = false`，对其它机型、其它模式零影响。

调用方是 `DShot::handle_flip_recovery()`：

```cpp
void DShot::handle_flip_recovery()
{
    flip_recovery_control_s msg;
    const bool updated = _flip_recovery_sub.update(&msg);

    // 话题超时（模块退出/重启）-> 立即放手
    if (!updated) {
        if (_mixing_output.recoveryActive() && hrt_elapsed_time(&_last_flip_recovery) > 200_ms) {
            _mixing_output.setRecoveryOutputs(false, nullptr);
        }
        return;
    }

    _last_flip_recovery = msg.timestamp;

    const bool drive = (msg.action == flip_recovery_control_s::ACTION_DRIVE);

    float outputs[MAX_ACTUATORS] {};
    if (drive) {
        for (unsigned i = 0; i < 4; ++i) {
            const float control = msg.control[i];
            outputs[i] = (control > 0.f) ? control : -control;   // 取绝对值
        }
    }

    _mixing_output.setRecoveryOutputs(drive, outputs);
}
```

`200 ms` 超时是兜底：万一 `flip_recovery` 崩了或被杀，电机不会一直转。

## 8.2 已确认：电调支持反向（2026-11-19 实机测试）

拆桨上电，`actuator_test` 给 30% 短脉冲，读无桨机身的反作用角速度 `zgyro` 判定转向
（`+` 表示机身被推向俯视顺时针，即电机俯视逆时针）：

| 电机 | 正常方向 | `dshot reverse` 后 | 结论 | 正常转向（俯视） |
|---|---|---|---|---|
| 1 | **+233** | −267 | 可反向 | 逆时针 |
| 2 | **+271** | −328 | 可反向 | 逆时针 |
| 3 | **−349** | +275 | 可反向 | 顺时针 |
| 4 | **−290** | +202 | 可反向 | 顺时针 |

单位 mrad/s。**4/4 通过**，发命令 20 后立即恢复原方向。

附带结论：

- 电机编号与 PX4 标准 Quad-X 一致（1/2 同向、3/4 同向且相反），`CA_ROTORn_PX/PY` 映射可信
- 未解锁出力通道在官方固件里本来就存在（`actuator_test` 时 `actuator_outputs` = 298 而 `armed=False`）

测量方法、原始波形和两种失败的测量方案见 [TEST-REPORT.md](TEST-REPORT.md)。

## 8.3 仍待做：驱动层换向时序

现在 `control[i]` 的**符号被丢弃**了，所有电机都按出厂方向转。要走完整翻正还需要：

1. **换向时机**：DShot 规范要求方向命令在电机**停转**时发送。
   `DShot::updateOutputs()` 里只有 `output == DSHOT_DISARM_VALUE(0)` 才会发命令帧，
   所以必须先停机、发命令、等电调处理、再给油门。
   参考 LLJ5 的做法：停机 → 连发 10 帧 → 等待。
2. **命令通道**：PX4 原生已有 `DShot_cmd_spin_direction_normal(20)` / `reversed(21)`，
   `_current_command` 机制可直接复用，但一次只能发一个 motor_mask，
   高/低位若转向不同要分两轮发。

建议的实现：

```cpp
// ACTION_DRIVE 的第一个阶段：油门保持 0，对 rev_mask 发一次 21，对 fwd_mask 发 20
if (drive && phase == Direction && !_current_command.valid()) {
    _current_command.command = msg.rev_mask ? DShot_cmd_spin_direction_reversed
                                            : DShot_cmd_spin_direction_normal;
    _current_command.motor_mask = msg.rev_mask;
    _current_command.num_repetitions = 10;
    phase = Throttle;
}

// 第二阶段才真正给油门
if (drive && phase == Throttle) { ... }

// 退出：对全部发一次 20，把方向复位
if (!drive && _direction_dirty) { ... }
```

## 8.4 测试方法

### 电调能力：已完成验证

PX4 原生就有这个 CLI：

```
dshot reverse -m 1      # 对 Motor1 发命令 21（反转），重复 10 帧
dshot normal  -m 1      # 发命令 20（恢复）
dshot normal            # 不带 -m 则四路一起恢复
```

**本板（v2-AIO-35A = Bluejay 0.19.2）已于 2026-11-19 实测确认四路全部支持**，无需再验证。
若换了板子或刷过电调固件，按 [TEST-REPORT.md](TEST-REPORT.md) 的方法复测一次即可。

### 35A 与 45A 的差别（影响实现路线）

| | v2-AIO-35A | v2-AIO-45A |
|---|---|---|
| 电调 | 4×35A **Bluejay** | 4×45A **AM32** |
| MCU | 8-bit SiLabs EFM8 | 32-bit AT32F421 |
| 3D 油门（负油门反转） | **不支持** | **支持** |
| 方向命令 20/21 | 支持 | 支持 |

所以本板只能走方向命令，`MixingOutput` 里清 `_reversible_mask` 是必须的。
注意别和老款 `MicoAir743-AIO-35A`（非 v2，AM32）搞混。

### 再测未解锁出力

```
param set FLIP_EN 1
commander mode flip
```

用 `listener flip_recovery_control` 确认模块在发 `ACTION_DRIVE`，
然后看电机是否在**未解锁**状态下按 `control[]` 的绝对值转起来。

**这一步只能验证"能不能转"，方向还不对**——因为符号被丢弃了，要等 8.3 的时序接入。

# 8.5 本轮安全加固（2026-12-06）

这一轮把翻正模式从"能跑"改成"不会害死人"，同时修掉两个会误伤正常飞行的隐患。

## 8.5.1 空中禁止切入翻正模式

原来 `mode_req_prevent_arming` 只拦**解锁**，不拦**模式切换**。空中拨到（或上位机误发）
翻正模式会走这条失效链：

```
control_mode 对该模式不置任何 flag
  -> ControlAllocator::publish_actuator_controls() 直接 return，不再发布 actuator_motors
  -> FunctionMotors::value() 不检查数据新鲜度，沿用最后一帧油门
  => 定油门 + 无姿态控制，而且不会自愈
```

修复：`UserModeIntention::change()` 在 `isArmed()` 时无条件拒绝
`NAVIGATION_STATE_FLIP_RECOVERY`。四个入口（RC 模式槽、MAVLink `DO_SET_MODE`、
ROS `SET_NAV_STATE`、命令行 `commander mode flip`）全部汇到这个函数，一处拦死。
**不能用 `mode_req_prevent_arming` 判断** —— RTL / Land / Orbit / Precision Landing
也带这个标志，但它们在空中必须允许切换。

兜底：`FlipRecovery::Run()` 发现已解锁却仍在本模式（强制解锁、failsafe 改写 nav_state
等异常路径）立即 `requestExitMode()`。这条必须放在 Done/Failed 判断之前：armed 时
`_safe=false`，规划器只会停在 `Idle`，永远不会走到 Done/Failed。

## 8.5.2 任意模式可用遥控上锁

原来 `Commander::disarm()` 要求"已落地"，或者"手动油门模式 + 遥控 + `COM_DISARM_MAN`"，
Position（`climb_rate_enabled=true`）和 Offboard（`manual_enabled=false`）都被拒绝，
空中失控只能靠急停（kill）。

现在 `COM_DISARM_MAN` 扩成三档，**默认 2**：

| 值 | 行为 |
|---|---|
| 0 | 未落地一律禁止上锁 |
| 1 | 仅 Stabilized / Acro / Manual 等手动油门模式允许遥控上锁 |
| 2（默认） | **任意模式**允许遥控**开关 / 按钮**空中上锁；摇杆手势仍然禁止 |

摇杆手势故意不放：Position 下打满偏航 + 油门到底是常见动作，误触发会直接停桨。
另外 `Commander::disarm()` 现在在**空中上锁**时额外打一条 critical 日志
（`Disarmed in flight by <原因>`），事后查日志能一眼定位。

> ⚠️ 设成 2 之后，空中拨解锁开关 = 桨立刻停 = 飞机掉下来。这是有意的应急行为。

## 8.5.3 翻正期间禁止改写电调状态

DShot 命令只在该路输出为 `DSHOT_DISARM_VALUE` 时才发得出去，而翻正期间未解锁，
空闲通道正好是 disarmed 值 —— 一条残留或误发的方向 / 3D / 存盘命令会**直接写进电调
Flash**，等翻正结束解锁后电机就反着转。现在四层拦截：

| 层 | 拦截 |
|---|---|
| `handle_flip_recovery()` | 进入翻正时作废排队中的 `_current_command` |
| `Run()` 消费 CLI 命令 | 翻正期间拒绝 `isPersistentCommand()`（方向 1/2、3D on/off、save） |
| `handle_vehicle_commands()` | 翻正期间拒绝 MAVLink `CONFIGURE_ACTUATOR` 的 2/3/4/5 类型，回 `TEMPORARILY_REJECTED` |
| `updateOutputs()` | 翻正期间不发任何命令，也**不做 3D 换算**（3D 会把油门映射到 1049..2047 反转区间） |

**结论：翻正不会留下任何电调状态。** 翻正结束后解锁，电机方向与翻正前完全一致。

> 如果你已经手动执行过 `dshot reverse -m N` + `dshot save -m N`，那是**永久**写进电调的，
> 和翻正无关，必须用 `dshot normal -m N` + `dshot save -m N` 改回来。
> 方向信息只能通过串口遥测（`dshot telemetry`）读到 `Rotation Direction` / `3D Mode`，
> 双向 DShot（bdshot）本身不回报方向。

## 8.5.4 双向 DShot（bdshot）复核

`78d168033c` 已复核并保留：TIM1 CH1-4（PE14/PE13/PE11/PE9）的 `gpio_out` 与 `gpio_in`
都改成 **内部上拉 + 25 MHz 压摆率**（官方 1.17.0 是 50 MHz 无上拉），
与厂商 `MicoAir743-v2_PX4-v1.17.0_bdshot-fixed` 的寄存器值逐位一致
（`0x0009144E/4D/4B/49` vs 官方 `0x0008184E/4D/4B/49`）。
DShot 位时序由定时器产生，未改动；bdshot 只是让 ESC 的 GCR 回传在长走线上能被正确解码。
**bdshot 只提供 RPM 回传，与电机方向无关**（`DSHOT_BIDIR_EN`）。

# 9. Flash 占用

v1.17.0 基线在 `micoair_h743-v2` 上剩余约 61 KB。

| 项 | 估算 |
|---|---|
| `FlipRecovery.cpp` + 模块骨架 | +0.8 KB |
| `FlipPlanner.hpp`（模板/内联） | +0.4 KB |
| 新消息（含 `control[4]`） | +0.2 KB |
| Commander / ui.hpp / mode_requirements 分支 | +0.5 KB |
| 参数（13 个） | +0.6 KB |
| **合计** | **约 +2.5 KB** |

---

# 参考

| 项目 | 说明 |
|---|---|
| PX4 PR #29750 | 原生反乌龟方案（commander/allocator/dshot 全链路），手控触发 |
| [LLJ5/PX4_Turtle_Mico](https://github.com/LLJ5/PX4_Turtle_Mico) | 自动右翻，基线同为 v1.17.0 |
| [BENSHLOMO/px4-fpv-extensions](https://github.com/BENSHLOMO/px4-fpv-extensions) | 21 个 `TRTL_*` 参数，MicoAir H743 V2 验证过 |
| ArduPilot `mode_turtle.cpp` | 原生 turtle 模式 |
