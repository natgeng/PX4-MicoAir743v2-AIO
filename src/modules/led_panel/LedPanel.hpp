/****************************************************************************
 * led_panel 模块
 *
 * 把 PX4 的车辆状态翻译成「灯板该显示什么」，通过 TX8（UART8 / ttyS7）发给
 * 灯板上的 CH32V003。
 *
 * 分工原则：
 *   PX4 只决定「显示哪种模式 / 哪个子状态 / 哪个错误码」，
 *   具体的呼吸、扫灯、闪灯节奏全部由 CH32V003 本地生成。
 *   这样航电侧不需要按毫秒级发包，CH32V003 也不需要被高频刷新。
 *
 * 什么是「一般模式」：
 *   灯板进入 mode 7 后，PXO 用 CMD 0x02 告诉它当前处于哪个阶段：
 *     启动红灯 -> 自检扫灯 -> 允许解锁（外圈蓝呼吸 + 中心红）
 *     -> 已解锁（中心蓝） / 禁止解锁（红闪灯语，次数 = 原因码）
 ****************************************************************************/
#pragma once

#include <px4_platform_common/module.h>
#include <px4_platform_common/module_params.h>
#include <px4_platform_common/px4_work_queue/ScheduledWorkItem.hpp>

#include <uORB/Subscription.hpp>
#include <uORB/SubscriptionInterval.hpp>
#include <uORB/topics/battery_status.h>
#include <uORB/topics/estimator_status_flags.h>
#include <uORB/topics/manual_control_setpoint.h>
#include <uORB/topics/parameter_update.h>
#include <uORB/topics/vehicle_status.h>

#include <drivers/drv_hrt.h>

namespace led_panel
{
// 灯板固件的模式号（协议 CMD 0x01 的 DATA[0]），两侧必须一致。
enum Mode : uint8_t {
	ModeOff = 0,
	ModeRedSteady = 1,     // 红常亮：纯静态 GPIO，无 PWM、无频闪
	ModeBlueSteady = 2,    // 蓝常亮：同上
	ModePoliceSplit = 3,   // 警灯·左右对分
	ModePoliceFlash = 4,   // 警灯·全闪
	ModePoliceWigwag = 5,  // 警灯·双闪
	ModeSelftest = 6,      // 旧版自检扫灯（红1->蓝1->...）
	ModeStatus = 7,        // 一般模式：由 CMD 0x02 驱动
};

// 一般模式下的子状态（协议 CMD 0x02 的 DATA[0]）
enum Status : uint8_t {
	StatusBoot = 0,      // 全红常亮
	StatusSelftest = 1,  // 外圈 2..7 依次变蓝
	StatusArmReady = 2,  // 外圈蓝呼吸 + 中心红常亮
	StatusArmed = 3,     // 中心蓝常亮，外圈蓝常亮（暗）
	StatusDenied = 4,    // 禁止解锁：红灯语，DATA[1] 为原因码
};

// 灯语原因码（CMD 0x02 的 DATA[1]），灯板按次数闪红灯
enum Reason : uint8_t {
	ReasonNone = 0,
	ReasonRc = 1,         // 无遥控信号
	ReasonBattery = 2,    // 电池未接 / 电压告警
	ReasonEstimator = 3,  // 姿态或航向未对准
	ReasonOther = 9,      // 其它（多数 pre-flight 检查未过）
};

constexpr uint8_t kMaxMode = 7;
constexpr uint8_t kAuxChannels = 6;
} // namespace led_panel

class LedPanel : public ModuleBase<LedPanel>, public ModuleParams, public px4::ScheduledWorkItem
{
public:
	LedPanel();
	~LedPanel() override;

	static int task_spawn(int argc, char *argv[]);
	static int custom_command(int argc, char *argv[]) { return print_usage("unknown command"); }
	static int print_usage(const char *reason = nullptr);
	int print_status() override;

private:
	void Run() override;

	void parametersUpdated();
	bool openSerial();
	void closeSerial();
	bool writeFrame(uint8_t cmd, const uint8_t *data, uint8_t len);
	void pushState(uint8_t mode, uint8_t status, uint8_t reason);

	uint8_t selectedMode() const;
	uint8_t statusSubState(uint8_t &reason) const;
	uint8_t denyReason() const;
	float auxValue(uint8_t channel) const;

	uORB::SubscriptionInterval _parameter_update_sub{ORB_ID(parameter_update), 1_s};
	uORB::Subscription _manual_sub{ORB_ID(manual_control_setpoint)};
	uORB::Subscription _status_sub{ORB_ID(vehicle_status)};
	uORB::Subscription _battery_sub{ORB_ID(battery_status)};
	uORB::Subscription _estimator_flags_sub{ORB_ID(estimator_status_flags)};

	manual_control_setpoint_s _manual{};
	vehicle_status_s _status{};
	battery_status_s _battery{};
	estimator_status_flags_s _estimator_flags{};

	DEFINE_PARAMETERS(
		(ParamInt<px4::params::LED_EN>)        _param_en,
		(ParamInt<px4::params::LED_SERIAL>)    _param_serial,
		(ParamInt<px4::params::LED_RC_CH>)      _param_rc_ch,
		(ParamInt<px4::params::LED_MODE>)      _param_mode,
		(ParamInt<px4::params::LED_POS_HI>)    _param_pos_hi,
		(ParamInt<px4::params::LED_POS_MID>)   _param_pos_mid,
		(ParamInt<px4::params::LED_POS_LO>)    _param_pos_lo,
		(ParamInt<px4::params::LED_SELFTEST>)  _param_selftest
	)

	int _fd{-1};
	char _port[16]{};
	uint8_t _serial_index{0xFF};

	// 启动序列：全红 -> 自检 -> 交给拨杆/参数
	hrt_abstime _start_time{0};
	bool _boot_done{false};

	// 上一次真正发出去的帧，用于「变化才发 + 定时心跳」
	uint8_t _last_mode{0xFF};
	uint8_t _last_status{0xFF};
	uint8_t _last_reason{0xFF};
	hrt_abstime _last_tx{0};

	hrt_abstime _last_open_attempt{0};
	bool _open_warned{false};

	uint32_t _tx_count{0};
	uint32_t _tx_errors{0};
};
