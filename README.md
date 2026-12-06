# PX4 v1.17.0 · MicoAir743v2-AIO-35A 二次开发

> 基于 PX4 v1.17.0 的两个独立改动分支，都在同一块板子上编译与验证。
> 本仓库是 [PX4/PX4-Autopilot](https://github.com/PX4/PX4-Autopilot) 的 fork，`main` 保持上游，改动全部在下面的分支里。

| 项目 | 值 |
|---|---|
| 基线 | PX4 v1.17.0（`d6f12ad1c4f70ad3230afd7d86e971421e02fef4`） |
| 硬件 | MicoAir743v2-AIO-35A（PX4 target `micoair_h743-v2`，board_id 1179） |
| 飞控 | STM32H743VIH6，BMI088 + BMI270，SPL06 |
| 电调 | 4 × 35 A **Bluejay 0.19.2**（8-bit SiLabs EFM8） |
| 固件余量 | app 约 1.9 MB / 上限 1.92 MB，**剩余约 61 KB** |
| 电调换向 | **4/4 电机支持 DShot 方向命令 20/21**（2026-11-19 实测，见第一节第 8 小节） |

> 注意：45A 版是 **AM32**（32-bit），电调能力和本分支的假设不同。
> 也不要把第一代 `MicoAir743-AIO-35A`（非 v2，AM32）混进来。

---

# 分支导航

| 分支 | 内容 | 状态 |
|---|---|---|
| [`fix/bdshot-micoair743v2-aio`](https://github.com/natgeng/PX4-MicoAir743v2-AIO/tree/fix/bdshot-micoair743v2-aio) | 双向 DShot 修复 —— 让本板的 RPM 遥测能用 | 可用 |
| [`feat/flip-recovery`](https://github.com/natgeng/PX4-MicoAir743v2-AIO/tree/feat/flip-recovery) | 侧翻 / 倒扣自动翻正 —— 新增一个飞行模式（**仅上位机触发**） | 模式/算法/电调换向已验证，驱动时序待接入 |
| [`feat/led-panel`](https://github.com/natgeng/PX4-MicoAir743v2-AIO/tree/feat/led-panel) | 外接状态灯板 —— TX8 驱动 CH32V003 七灯板，双拨杆组合（主杆选类别：常亮 / 灯语 / 警灯，副杆选种类） | 灯板已实机验证，PX4 侧待编译 |

各分支独立编译，都**已包含** `bdshot` 修复。

```
v1.17.0
  └── fix/bdshot-micoair743v2-aio   （双向 DShot 修复）
        ├── feat/flip-recovery      （+ 侧翻自动纠正）
        └── feat/led-panel          （+ 外接状态灯板，等于 flip-recovery + 灯板）
```

---

# ⚠️ 2026-12-06 安全加固（两个功能分支都已包含）

| 改动 | 说明 |
|---|---|
| **空中禁止切入翻正模式** | 原来 `mode_req_prevent_arming` 只拦解锁、不拦模式切换，空中切过去 = 定油门 + 无姿态控制且不自愈。现在 `UserModeIntention::change()` 在 armed 时无条件拒绝 |
| **翻正只由上位机触发** | 删除 `COM_FLTMODE<n> = 17` 映射、模式要求里的 `manual_control`、`FLIP_RC_CONFIRM` 参数与油门杆检查；遥控拨杆不可能误触发，无遥控器也能翻正 |
| **任意模式可用遥控上锁（默认）** | `COM_DISARM_MAN` 默认 2：Position / Offboard 空中也能用**遥控解锁开关**停桨（摇杆手势仍禁止）。空中上锁会打 critical 日志 |
| **翻正期间禁止改写电调** | 修掉"翻正结束解锁后电机反转"：翻正时拒绝方向 1/2、3D on/off、save 命令，也不做 3D 换算 |
| **灯板不影响核心功能** | `LED_EN` 默认 0；`LED_SERIAL` 只接受 7（TX8）；串口 `O_NONBLOCK`，不会卡住工作队列 |

### 飞控"自己上锁"的全部能力（除降落外）

| 路径 | 触发 | 空中可否 |
|---|---|---|
| `kill_switch` | kill 开关/手势，`COM_KILL_DISARM`（默认 5 s）后 | 是（kill 置位那一刻桨就停） |
| `lockdown` | throw launch / HITL | 是 |
| `failsafe` → `Action::Disarm` | 见下 | 是 |
| RC 开关 / 按钮 | `COM_DISARM_MAN`（默认 2） | **是（本轮默认放开）** |
| MAVLink `ARM_DISARM` `param2=21196` / `commander disarm -f` | 强制 | 是（原有能力） |

failsafe 选出 `Action::Disarm` 的来源：`NAV_DLL_ACT`（默认 0=Disabled，**别设成 Disarm**）、
`COM_OBL_RC_ACT`（默认 0=Position，7=Disarm，飞 Offboard 时别设）、
spoolup 窗口内的电池不健康 / 电调解锁失败、起飞早期窗口内的失效检测严重失效。
本轮**没有**改动任何自动上锁的触发条件。

---

# 一、侧翻自动纠正 flip_recovery

> 完整文档：[`docs/flip-recovery/README.md`](https://github.com/natgeng/PX4-MicoAir743v2-AIO/blob/feat/flip-recovery/docs/flip-recovery/README.md)
> 实测报告：[`docs/flip-recovery/TEST-REPORT.md`](https://github.com/natgeng/PX4-MicoAir743v2-AIO/blob/feat/flip-recovery/docs/flip-recovery/TEST-REPORT.md)

## 它做什么

落地侧翻或完全倒扣后，用一个**原生飞行模式**接管电机：按当前姿态自动选出"高位两路"和"低位两路"，
让高位产生力矩把机身翻回正立，然后自动切回常规模式。

- 高位离翻正转轴最远，力臂最大，负责产生力矩
- 低位就在转轴上，力臂≈0，只负责"抬一点"卸掉地面压力、减小摩擦

## 三步用起来

### 1. 编译刷写

```bash
git checkout feat/flip-recovery
make micoair_h743-v2_default
```

只刷 app，**不要动 bootloader**。QGC 选 `.px4` 文件即可。

### 2. 参数

```
param set FLIP_EN 1            # 总开关，0 = 上位机切进模式也不转桨
param save
```

> 翻正模式**不能**通过 `COM_FLTMODE<n>` 映射到遥控档位（17 已从枚举删除），只能上位机触发。

| 参数 | 默认 | 作用 |
|---|---|---|
| **`FLIP_EN`** | 0 | 总开关 |
| **`FLIP_THR_HIGH`** | 0.20 | 高位组油门（决定翻正快慢），从 0.15 起步 |
| **`FLIP_THR_LOW`** | 0.10 | 低位组油门（卸压/减摩擦），应明显低于高位 |
| **`FLIP_LOW_MODE`** | 0 | 低位转向：0=Auto 1=强制正转 2=强制反转 3=关闭 |
| **`FLIP_MODE`** | 0 | 0=翻过去（90–180° 抬高位翻过 180°）、1=压回去 |
| `FLIP_ENTRY_ANG` | 75 | 超过这个倾角才出力 |
| `FLIP_STOP_ANG` | 60 | 低于这个倾角收油，交给重力 |
| `FLIP_EXIT_MODE` | 2 | 翻完自动切回的模式（2 = Position） |
| `FLIP_SLEW` / `FLIP_TIME` | 0.50 / 3.0 | 油门上升率 / 总出力上限 |
| `FLIP_MIN_PROG` / `FLIP_PROG_T` | 3.0 / 0.80 | 进度检查阈值 / 起始时间 |

> `FLIP_RC_CONFIRM` 已随遥控路径删除。

### 3. 触发

**只支持上位机。** `COM_FLTMODE<n>` 不再接受 17，模式要求里也不再需要 `manual_control`，
模块不订阅任何遥控通道 —— 遥控拨杆不可能误触发，没有遥控器也能翻正。
所有方式最终都落到 `vehicle_status.nav_state = 16`。

#### A. QGC / MAVLink

QGC -> **MAVLink Console**（部分版本在 "Analyze Tools" 下）-> `commander mode flip`。

或发标准 `MAV_CMD_DO_SET_MODE`（`command = 176`）：`param1 = 1`、`param2 = 12`。

#### B. ROS2 话题（和发降落一样简单）

```python
from px4_msgs.msg import VehicleCommand

cmd = VehicleCommand()
cmd.timestamp        = int(self.get_clock().now().nanoseconds / 1000)
cmd.command          = 10071     # VEHICLE_CMD_SET_NAV_STATE
cmd.param1           = 16.0      # NAVIGATION_STATE_FLIP_RECOVERY
cmd.target_system    = 1
cmd.target_component = 1
cmd.from_external    = True
self.cmd_pub.publish(cmd)
```

对比发降落只差一行：那边是 `cmd.command = VehicleCommand.VEHICLE_CMD_NAV_LAND`。
`10071` 直接给 `nav_state` 数值，不用换算 `custom_mode` 位域。

#### C. 板载命令行

```
commander mode flip
```

### 4. 执行结果回传

翻正结束（成功或失败）后模块持续发布 `flip_recovery_status`，上位机订阅它就能发下一步：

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
所以上位机要按**跳变**去重，或者用 `session_id` 区分不同的尝试。

### 5. 观测与退出

```
listener flip_recovery_control      # 倾角、zone、掩码、逐路油门
listener flip_recovery_status       # 执行结果、时长、失败原因
flip_recovery status                # 全部内部状态
```

退出：上位机切到其它模式 / 翻完自动切回 `FLIP_EXIT_MODE` / `FLIP_EN=0`。
（遥控拨杆已无法进入本模式。）

### 6. 安全约束（已内置）

| 约束 | 实现 |
|---|---|
| 该模式下禁止解锁 | `mode_req_prevent_arming` |
| **空中禁止切入本模式** | `UserModeIntention::change()` 在 armed 时无条件拒绝 |
| 只在未解锁 + 已落地时出力 | 模块内 `_safe` 判定；armed 时立即请求退出模式 |
| 出力超时 | `FLIP_TIME`，默认 3 s |
| 方向配反自动停 | 0.8 s 内倾角没减小就 `Failed` |
| 失败后必须退出模式才能重试 | `_rearm_needed` |
| **翻正期间禁止改写电调方向 / 3D / 存盘** | `DShot::isPersistentCommand()` 四层拦截 |

### 7. 当前限制

- **桨能转，但方向只有出厂方向** —— DShot 反向的命令通路已验证（见下），
  但驱动层的「停机 → 发方向命令 → 再给油门」时序还没接进 `DShot.cpp`。
  现有 `dshot reverse/normal/3d_on/3d_off/save` 是**永久改写电调**，不是运行时换向；
  翻正期间这些命令一律被拒绝，所以翻正不会留下任何电调状态。
- 只支持 Quad-X（`CA_ROTOR_COUNT = 4`）。

### 8. 电调换向：已实测确认（2026-11-19）

在这块板子（v2-AIO-35A，Bluejay 0.19.2）上拆桨实测，**4/4 电机都能反向并立即恢复**：

| 电机 | 正常方向 | `dshot reverse` 后 | 正常转向（俯视） |
|---|---|---|---|
| 1 | +233 | −267 | 逆时针 |
| 2 | +271 | −328 | 逆时针 |
| 3 | −349 | +275 | 顺时针 |
| 4 | −290 | +202 | 顺时针 |

数值是无桨时起步的机身反作用角速度 `zgyro`（mrad/s），符号即转向——无桨电机肉眼难辨，
BSHOT 遥测关闭，所以用机身反力矩做客观测量。方法、原始波形和两种失败的测量方案见
[测试报告](https://github.com/natgeng/PX4-MicoAir743v2-AIO/blob/feat/flip-recovery/docs/flip-recovery/TEST-REPORT.md)。

顺带确认：**电机编号与 PX4 标准 Quad-X 一致**（1/2 同向、3/4 同向且相反），
翻正算法用 `CA_ROTORn_PX/PY` 选边不会错位。

---

# 二、双向 DShot 修复 fix/bdshot-micoair743v2-aio

## 症状

配好双向 DShot 后，`esc_status` 里没有 RPM，Betaflight 那套 RPM 滤波用不上；
PX4 侧表现为电调遥测缺失。

## 根因

M1–M4 的 GPIO 复用配置里，**输出摆率和上拉都没配**，导致 DShot 反向帧（电调回传的 GCR 编码）
在信号线上被削顶，飞控收不到。

## 修复

`boards/micoair/h743-v2/src/timer_config.cpp`（以及 `h743-aio/` 对应文件）里给 `motorOutput()`
加了封装，输出/输入两个方向都设 `GPIO_SPEED_25MHz` + `GPIO_PULLUP`：

| 通道 | 修改前 | 修改后 |
|---|---|---|
| M1 | `0x8184E` | `0x0009144E` |
| M2 | `0x8184E` | `0x0009144D` |
| M3 | `0x8184E` | `0x0009144B` |
| M4 | `0x8184E` | `0x00091449` |

## 验证

```
dshot status          # 看 bidirectional dshot 是否 enabled
listener esc_status   # 看 rpm 是否有非零值（转桨时）
```

---

# 刷写注意

| 项 | 说明 |
|---|---|
| 只刷 app | QGC 选 `.px4` 文件，勾选"仅刷写飞控固件" |
| bootloader | **不要动**。MAVLink / `.px4` 刷写都不会覆盖，也不会丢电调校准 |
| 电调固件 | 改方向命令会**持久写入电调 EEPROM**，测试完务必 `dshot normal -m <n>` 复位 |
| 螺旋桨 | 任何电调/电机相关测试前必须拆桨 |

---

# 许可

沿用 PX4 的 BSD-3-Clause。`main` 分支的上游内容版权归 PX4 Development Team。
