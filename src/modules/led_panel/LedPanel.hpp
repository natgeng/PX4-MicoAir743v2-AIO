/****************************************************************************
 * led_panel 模块
 *
 * 把 PX4 的车辆状态翻译成「灯板该显示什么」，通过 TX8（UART8 / ttyS7）发给
 * 灯板上的 CH32V003。
 *
 * 分工原则：
 *   PX4 只决定「显示哪种模式 / 哪个子状态 / 哪个错误编号 / 哪些运行时标志」，
 *   具体的呼吸、扫灯、闪灯节奏全部由 CH32V003 本地生成。
 *   这样航电侧不需要按毫秒级发包，CH32V003 也不需要被高频刷新。
 *
 * 两个拨杆（都是三档）：
 *   主拨杆 LED_CAT_CH  选类别：常亮 / 灯语 / 警灯
 *   副拨杆 LED_SUB_CH  选该类别里的第几种
 *   组合结果见 mapMode() 的表。任一拨杆通道填 0 就改用对应的固定参数
 *   （LED_CAT / LED_SUB），所以两个拨杆都不接也能跑。
 *
 * 什么是「一般模式」：
 *   灯板进入 mode 7 后，PX4 用 CMD 0x02 告诉它当前处于哪个阶段：
 *     启动红灯 -> 自检扫灯 -> 允许解锁（外圈蓝呼吸 + 中心红）
 *     -> 已解锁（7 颗全蓝静态）
 *     -> 自检后有错：错误编号以 7 位二进制位图显示（LED1 = bit0，亮 = 红）
 *   另外两个运行时标志可以压过子状态：
 *     定位丢失（仅解锁后） 7 颗全蓝 2 Hz 闪烁，恢复后自动回到全蓝常亮
 *     电量低于安全值        7 颗红蓝 1.67 Hz 交替（优先级最高）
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
#include <uORB/topics/vehicle_local_position.h>
#include <uORB/topics/vehicle_status.h>

#include <drivers/drv_hrt.h>

namespace led_panel
{
// 灯板固件的模式号（协议 CMD 0x01 的 DATA[0]），两侧必须一致。
enum Mode : uint8_t {
	ModeOff = 0,
	ModeRedSteady = 1,     // 红常亮：纯静态 GPIO，无 PWM、无频闪
	ModeBlueSteady = 2,    // 蓝常亮：同上
	ModePoliceSplit = 3,   // 警灯·对分（左弧红 <-> 右弧蓝，1080 ms）
	ModePoliceFlash = 4,   // 警灯·全闪（红三连 -> 蓝三连，1500 ms）
	ModePoliceWigwag = 5,  // 警灯·双闪 wig-wag（1820 ms）
	ModeSelftest = 6,      // 旧版自检扫灯（红1->蓝1->...）
	ModeStatus = 7,        // 一般模式：由 CMD 0x02 驱动
};

// 一般模式下的子状态（协议 CMD 0x02 的 DATA[0]）
enum Status : uint8_t {
	StatusBoot = 0,      // 全红常亮
	StatusSelftest = 1,  // 外圈 2..7 依次变蓝
	StatusArmReady = 2,  // 外圈蓝呼吸 + 中心红常亮
	StatusArmed = 3,     // 7 颗全蓝，纯静态
	StatusError = 4,     // 自检后有错：DATA[1] 的错误编号按二进制位图显示
};

// 错误编号（CMD 0x02 的 DATA[1]）。
// 灯板按 7 位二进制位图显示：LED1 = bit0（最低位），亮的灯为红色。
// 例：16 号 = 0b0010000 = 只有 LED5 亮。
// 编号只取 1..127；0 表示「未知」，灯板会全红兜底。
enum Error : uint8_t {
	ErrorNone = 0,
	ErrorRc = 1,          // 遥控信号无效
	ErrorBattery = 2,     // 电池未接
	ErrorBatteryLow = 3,  // 电池电压告警
	ErrorTilt = 4,        // 姿态未对准
	ErrorYaw = 5,         // 航向未对准
	ErrorMag = 6,         // 磁罗盘故障或磁场被干扰
	ErrorNoPosition = 7,  // 没有水平定位信息
	ErrorNoHeight = 8,    // 没有任何高度源在融合
	ErrorOther = 16,      // 其它 pre-flight 检查未过
};

// 运行时标志（CMD 0x02 的 DATA[2]），可压过子状态。
// 优先级：FlagBattLow > FlagPosLost > 子状态。
enum Flag : uint8_t {
	FlagNone = 0,
	FlagPosLost = 1 << 0,  // 水平定位丢失：全蓝 2 Hz 闪烁
	FlagBattLow = 1 << 1,  // 电量低于安全值：红蓝 1.67 Hz 交替
};

constexpr uint8_t kMaxMode = 7;
constexpr uint8_t kAuxChannels = 6;

// 主拨杆选「类别」，副拨杆选「类别里的第几种」，两者组合出最终模式。
// 这样拨杆上只有两个语义层次，改类别不用动种类，改种类不用动类别。
enum Category : uint8_t {
	CatOff = 0,       // 全灭
	CatSteady = 1,    // 红蓝常亮
	CatLanguage = 2,  // 灯语（状态灯语 / 通道自检 / 错误位图）
	CatPolice = 3,    // 警灯
};

constexpr uint8_t kMaxCategory = 3;
constexpr uint8_t kMaxSub = 2;

// 类别 x 种类 -> 灯板模式号。种类是「类别内的序号」，不是模式号，
// 所以同一组副拨杆参数在三个类别下都有意义。
//   CatSteady    0 红常亮   1 蓝常亮      2 全灭
//   CatLanguage  0 状态灯语 1 通道自检点名 2 强制显示错误位图
//   CatPolice    0 对分     1 全闪        2 双闪 wig-wag
//   CatOff       副拨杆无效
uint8_t mapMode(uint8_t category, uint8_t sub);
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
	static bool serialConfiguredForOtherDriver();
	void closeSerial();
	bool writeFrame(uint8_t cmd, const uint8_t *data, uint8_t len);
	void pushState(uint8_t mode, uint8_t status, uint8_t code, uint8_t flags);

	uint8_t selectedCategory() const;
	uint8_t selectedSub() const;
	uint8_t selectedMode() const;
	int switchPosition(int32_t channel) const;
	uint8_t statusSubState(uint8_t &code) const;
	uint8_t errorCode() const;
	uint8_t runtimeFlags() const;
	float auxValue(uint8_t channel) const;

	uORB::SubscriptionInterval _parameter_update_sub{ORB_ID(parameter_update), 1_s};
	uORB::Subscription _manual_sub{ORB_ID(manual_control_setpoint)};
	uORB::Subscription _status_sub{ORB_ID(vehicle_status)};
	uORB::Subscription _battery_sub{ORB_ID(battery_status)};
	uORB::Subscription _estimator_flags_sub{ORB_ID(estimator_status_flags)};
	uORB::Subscription _local_pos_sub{ORB_ID(vehicle_local_position)};

	manual_control_setpoint_s _manual{};
	vehicle_status_s _status{};
	battery_status_s _battery{};
	estimator_status_flags_s _estimator_flags{};
	vehicle_local_position_s _local_pos{};

	DEFINE_PARAMETERS(
		(ParamInt<px4::params::LED_EN>)        _param_en,
		(ParamInt<px4::params::LED_SERIAL>)    _param_serial,
		(ParamInt<px4::params::LED_CAT_CH>)    _param_cat_ch,
		(ParamInt<px4::params::LED_CAT_HI>)    _param_cat_hi,
		(ParamInt<px4::params::LED_CAT_MID>)   _param_cat_mid,
		(ParamInt<px4::params::LED_CAT_LO>)    _param_cat_lo,
		(ParamInt<px4::params::LED_CAT>)       _param_cat,
		(ParamInt<px4::params::LED_SUB_CH>)    _param_sub_ch,
		(ParamInt<px4::params::LED_SUB_HI>)    _param_sub_hi,
		(ParamInt<px4::params::LED_SUB_MID>)   _param_sub_mid,
		(ParamInt<px4::params::LED_SUB_LO>)    _param_sub_lo,
		(ParamInt<px4::params::LED_SUB>)       _param_sub,
		(ParamInt<px4::params::LED_SELFTEST>)  _param_selftest
	)

	int _fd{-1};
	const bool _serial_reserved_at_start;

	// 启动序列：全红 -> 自检 -> 交给拨杆/参数
	hrt_abstime _start_time{0};
	bool _boot_done{false};

	// 本拍解析出来的类别与种类，Run() 里要用（灯语类别下 sub 2 = 强制错误位图）
	uint8_t _category{led_panel::CatOff};
	uint8_t _sub{0};

	// 上一次真正发出去的帧，用于「变化才发 + 定时心跳」
	uint8_t _last_mode{0xFF};
	uint8_t _last_status{0xFF};
	uint8_t _last_code{0xFF};
	uint8_t _last_flags{0xFF};
	hrt_abstime _last_tx{0};

	hrt_abstime _last_open_attempt{0};
	bool _open_warned{false};

	uint32_t _tx_count{0};
	uint32_t _tx_errors{0};
};
