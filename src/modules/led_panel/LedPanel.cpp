/****************************************************************************
 * led_panel 主模块
 *
 * 这个文件只做四件事：
 *   1. 把两个拨杆解析成「类别 + 种类」，再组合成灯板模式号
 *      （主拨杆选类别，副拨杆选类别里的第几种，见 mapMode()）
 *   2. 在一般模式（mode 7）下判断子状态：启动 / 自检 / 可解锁 / 已解锁 / 错误位图
 *      并算出两个运行时标志：水平定位丢失、电量低于安全值
 *   3. 把状态打包成最多 8 字节的帧，从 TX8（UART8）发给 CH32V003
 *   4. 状态不变时按 2 s 心跳重发，让灯板的 3 s 失联看门狗不至于误判
 ****************************************************************************/
#include "LedPanel.hpp"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <parameters/param.h>
#include <px4_platform_common/defines.h>

using namespace time_literals;

// 启动序列的时间轴（灯板自己也有节拍，这里只负责切状态）
static constexpr hrt_abstime kBootRedUs     = 300_ms;
static constexpr hrt_abstime kBootSelftestUs = 1700_ms;

// 状态不变时的重发周期，必须小于灯板 3 s 的失联超时
static constexpr hrt_abstime kHeartbeatUs   = 2_s;

// 灯板唯一允许占用的串口：TX8 = UART8 = /dev/ttyS7。
// 其它 ttyS* 是 TELEM / GPS / RC，灯板绝不能碰（见 openSerial）。
static constexpr uint8_t kLedPanelSerialIndex = 7;
static constexpr char kLedPanelPort[] = "/dev/ttyS7";
static constexpr int32_t kTelem4PortConfig = 104;

LedPanel::LedPanel() :
	ModuleParams(nullptr),
	ScheduledWorkItem(MODULE_NAME, px4::wq_configurations::lp_default),
	// Other serial drivers are started from their boot-time parameters before rc.board_extras.
	_serial_reserved_at_start(serialConfiguredForOtherDriver())
{
}

LedPanel::~LedPanel()
{
	closeSerial();
}

void LedPanel::parametersUpdated()
{
	// 拒绝非法串口号及与其他驱动冲突的配置。
	if (_fd >= 0 && (_param_serial.get() != kLedPanelSerialIndex || serialConfiguredForOtherDriver())) {
		closeSerial();
	}
}

bool LedPanel::serialConfiguredForOtherDriver()
{
	// NuttX UART open() allows multiple readers/writers; it is not an ownership check.
	// These are the port-selection parameters generated from the PX4 v1.17 serial configs.
	static constexpr const char *port_params[] {
		"MAV_0_CONFIG", "MAV_1_CONFIG", "MAV_2_CONFIG", "UXRCE_DDS_CFG",
		"GPS_1_CONFIG", "GPS_2_CONFIG", "SEP_PORT1_CFG", "SEP_PORT2_CFG",
		"RC_PORT_CONFIG", "RC_CRSF_PRT_CFG", "RC_SBUS_PRT_CFG", "RC_GHST_PRT_CFG", "RC_DSM_PRT_CFG",
		"TEL_FRSKY_CONFIG", "TEL_HOTT_CONFIG", "ISBD_CONFIG", "DSHOT_TEL_CFG", "MSP_OSD_CONFIG",
		"SENS_FTX_CFG", "MXS_SER_CFG", "UWB_PORT_CFG", "RBCLW_SER_CFG", "SENS_TFLOW_CFG",
		"SENS_BAHRS_CFG", "SENS_VN_CFG", "SENS_SBG_CFG", "SENS_MS_CFG", "SENS_ILABS_CFG",
		"SENS_LEDDAR1_CFG", "SENS_TFMINI_CFG", "SENS_ULAND_CFG", "SENS_SF0X_CFG",
		"SENS_EN_SF45_CFG", "SENS_CM8JL65_CFG", "VERTIQ_IO_CFG"
	};

	for (const char *name : port_params) {
		const param_t param = param_find_no_notification(name);
		int32_t value = 0;

		if (param != PARAM_INVALID && param_get(param, &value) == PX4_OK && value == kTelem4PortConfig) {
			return true;
		}
	}

	return false;
}

bool LedPanel::openSerial()
{
	const int32_t index = _param_serial.get();

	// 灯板只接在 TX8/UART8（/dev/ttyS7）上。其它口是 TELEM / GPS / RC，
	// 绝不能被灯板以 O_RDWR 抢走 —— 那会让 MAVLink 或 GPS 直接起不来。
	if (index != kLedPanelSerialIndex) {
		if (!_open_warned) {
			_open_warned = true;
			PX4_ERR("LED_SERIAL=%" PRId32 " refused: the panel is wired to TX8 only (ttyS%" PRIu8 ")",
				 _param_serial.get(), kLedPanelSerialIndex);
		}

		return false;
	}

	if (_serial_reserved_at_start || serialConfiguredForOtherDriver()) {
		if (!_open_warned) {
			_open_warned = true;
			PX4_ERR("TX8 is assigned to another driver; release TELEM4 and reboot before enabling the LED panel");
		}

		return false;
	}

	// 用 O_RDWR：NuttX 的部分串口驱动对只写打开不友好，而 UART8 的 RX 脚本来就在。
	// 加 O_NONBLOCK：灯板只是附加功能，绝不允许一次 write 卡住 lp 工作队列。
	_fd = ::open(kLedPanelPort, O_RDWR | O_NOCTTY | O_NONBLOCK);

	if (_fd < 0) {
		const int err = errno;

		if (!_open_warned) {
			_open_warned = true;
			PX4_ERR("open %s failed (%d)", kLedPanelPort, err);
		}

		return false;
	}

	// 115200 8N1，和灯板固件一致
	termios uart_config{};

	if (tcgetattr(_fd, &uart_config) < 0) {
		PX4_ERR("failed to read settings for %s", kLedPanelPort);
		closeSerial();
		return false;
	}

	uart_config.c_iflag = 0;
	uart_config.c_oflag = 0;               // 二进制协议不能做字符转换
	uart_config.c_lflag = 0;
	uart_config.c_cflag &= ~(CSIZE | PARENB | CSTOPB | CRTSCTS);
	uart_config.c_cflag |= CS8;            // 8 数据位
	uart_config.c_cflag |= (CLOCAL | CREAD);

	if (cfsetispeed(&uart_config, B115200) < 0 || cfsetospeed(&uart_config, B115200) < 0
	    || tcsetattr(_fd, TCSANOW, &uart_config) < 0) {
		PX4_ERR("failed to configure %s", kLedPanelPort);
		closeSerial();
		return false;
	}

	_open_warned = false;
	_last_mode = 0xFF;
	_last_status = 0xFF;
	PX4_INFO("led panel on %s", kLedPanelPort);
	return true;
}

void LedPanel::closeSerial()
{
	if (_fd >= 0) {
		::close(_fd);
		_fd = -1;
	}
}

// 协议帧：A5 5A | CMD | LEN | DATA[LEN] | SUM
// SUM = (CMD + LEN + DATA[0..LEN-1]) & 0xFF
bool LedPanel::writeFrame(uint8_t cmd, const uint8_t *data, uint8_t len)
{
	if (_fd < 0) {
		return false;
	}

	uint8_t frame[8];
	frame[0] = 0xA5;
	frame[1] = 0x5A;
	frame[2] = cmd;
	frame[3] = len;

	uint8_t sum = static_cast<uint8_t>(cmd + len);

	for (uint8_t i = 0; i < len; ++i) {
		frame[4 + i] = data[i];
		sum = static_cast<uint8_t>(sum + data[i]);
	}

	frame[4 + len] = sum;

	const int expected = 5 + len;

#if defined(__PX4_NUTTX)
	// Avoid queuing a truncated binary frame when the nonblocking UART buffer is full.
	int free_bytes = 0;

	if (ioctl(_fd, FIONSPACE, (unsigned long)&free_bytes) < 0 || free_bytes < expected) {
		_tx_errors++;
		return false;
	}
#endif

	const int written = static_cast<int>(::write(_fd, frame, expected));

	if (written != expected) {
		_tx_errors++;

		if (_tx_errors == 1) {
			PX4_WARN("led panel write failed (%d/%d)", written, expected);
		}

		return false;
	}

	_tx_count++;
	return true;
}

// 类别 x 种类 -> 灯板模式号。种类是「类别内的序号」，越界一律回落到 0。
uint8_t led_panel::mapMode(uint8_t category, uint8_t sub)
{
	if (sub > led_panel::kMaxSub) {
		sub = 0;
	}

	switch (category) {
	case led_panel::CatOff:
		return led_panel::ModeOff;

	case led_panel::CatSteady:
		// 0 红常亮 / 1 蓝常亮 / 2 全灭
		return (sub == 0) ? led_panel::ModeRedSteady
		       : (sub == 1) ? led_panel::ModeBlueSteady
		       : led_panel::ModeOff;

	case led_panel::CatLanguage:
		// 0 状态灯语 / 1 通道自检点名 / 2 强制错误位图（仍走 mode 7）
		return (sub == 1) ? led_panel::ModeSelftest : led_panel::ModeStatus;

	case led_panel::CatPolice:
		// 0 对分 / 1 全闪 / 2 双闪，与固件的模式号 3/4/5 一一对应
		return static_cast<uint8_t>(led_panel::ModePoliceSplit + sub);

	default:
		return led_panel::ModeOff;
	}
}

// 三档拨杆 -> 0/1/2；未配置通道或遥控失效时返回 -1，交给固定参数
int LedPanel::switchPosition(int32_t channel) const
{
	if (channel <= 0 || channel > static_cast<int32_t>(led_panel::kAuxChannels) || !_manual.valid) {
		return -1;
	}

	const float aux = auxValue(static_cast<uint8_t>(channel));

	if (!PX4_ISFINITE(aux)) {
		return -1;
	}

	if (aux > 0.33f) {
		return 0;   // 上

	} else if (aux < -0.33f) {
		return 2;   // 下
	}

	return 1;       // 中
}

// 主拨杆 -> 类别。非法值退回「灯语」，因为那是唯一会报告飞行状态的一档。
uint8_t LedPanel::selectedCategory() const
{
	int32_t value = _param_cat.get();

	switch (switchPosition(_param_cat_ch.get())) {
	case 0: value = _param_cat_hi.get(); break;

	case 1: value = _param_cat_mid.get(); break;

	case 2: value = _param_cat_lo.get(); break;

	default: break;
	}

	if (value < led_panel::CatOff || value > led_panel::kMaxCategory) {
		return led_panel::CatLanguage;
	}

	return static_cast<uint8_t>(value);
}

// 副拨杆 -> 类别内的种类序号
uint8_t LedPanel::selectedSub() const
{
	int32_t value = _param_sub.get();

	switch (switchPosition(_param_sub_ch.get())) {
	case 0: value = _param_sub_hi.get(); break;

	case 1: value = _param_sub_mid.get(); break;

	case 2: value = _param_sub_lo.get(); break;

	default: break;
	}

	if (value < 0 || value > static_cast<int32_t>(led_panel::kMaxSub)) {
		return 0;
	}

	return static_cast<uint8_t>(value);
}

uint8_t LedPanel::selectedMode() const
{
	return led_panel::mapMode(_category, _sub);
}

float LedPanel::auxValue(uint8_t channel) const
{
	switch (channel) {
	case 1: return _manual.aux1;
	case 2: return _manual.aux2;
	case 3: return _manual.aux3;
	case 4: return _manual.aux4;
	case 5: return _manual.aux5;
	case 6: return _manual.aux6;
	default: return 0.f;
	}
}

// pre-flight 检查没过时，挑一个最能让用户直接动手的错误编号。
// 顺序按「最容易排除的排前面」：先看遥控和电池，再看估计器。
uint8_t LedPanel::errorCode() const
{
	if (!_manual.valid) {
		return led_panel::ErrorRc;
	}

	if (!_battery.connected) {
		return led_panel::ErrorBattery;
	}

	if (_battery.warning != battery_status_s::WARNING_NONE) {
		return led_panel::ErrorBatteryLow;
	}

	if (!_estimator_flags.cs_tilt_align) {
		return led_panel::ErrorTilt;
	}

	if (!_estimator_flags.cs_yaw_align) {
		return led_panel::ErrorYaw;
	}

	if (_estimator_flags.cs_mag_fault || _estimator_flags.cs_mag_field_disturbed) {
		return led_panel::ErrorMag;
	}

	if (!_local_pos.xy_valid) {
		return led_panel::ErrorNoPosition;
	}

	// 四个高度源一个都没在融合，说明气压计/测距/视觉/GPS 全都没有高度
	if (!_estimator_flags.cs_baro_hgt && !_estimator_flags.cs_rng_hgt
	    && !_estimator_flags.cs_ev_hgt && !_estimator_flags.cs_gps_hgt) {
		return led_panel::ErrorNoHeight;
	}

	return led_panel::ErrorOther;
}

// 运行时标志：与子状态无关，可以叠加，灯板按优先级显示
uint8_t LedPanel::runtimeFlags() const
{
	uint8_t flags = led_panel::FlagNone;
	const bool armed = (_status.arming_state == vehicle_status_s::ARMING_STATE_ARMED);

	// 电量：电压告警一律报警；电池彻底断开只在解锁后才报警，
	// 否则会盖掉未解锁时的错误编号位图（电池未接 = 2 号）。
	if (_battery.warning >= battery_status_s::WARNING_LOW || (! _battery.connected && armed)) {
		flags |= led_panel::FlagBattLow;
	}

	// 水平定位：只看有没有 xy，不关心来源是 VIO、GNSS 还是光流。
	// 只在解锁后报警 —— 未解锁时没有定位本来就常见，交给错误编号位图去表达。
	if (armed && !_local_pos.xy_valid) {
		flags |= led_panel::FlagPosLost;
	}

	return flags;
}

uint8_t LedPanel::statusSubState(uint8_t &code) const
{
	code = led_panel::ErrorNone;

	if (_status.arming_state == vehicle_status_s::ARMING_STATE_ARMED) {
		return led_panel::StatusArmed;
	}

	if (_status.pre_flight_checks_pass) {
		return led_panel::StatusArmReady;
	}

	code = errorCode();
	return led_panel::StatusError;
}

void LedPanel::pushState(uint8_t mode, uint8_t status, uint8_t code, uint8_t flags)
{
	const hrt_abstime now = hrt_absolute_time();
	const bool heartbeat_due = (_last_tx == 0) || (now - _last_tx > kHeartbeatUs);

	// 模式帧：变化时发，或心跳到期时重发（灯板靠它重置失联看门狗）
	if (mode != _last_mode || heartbeat_due) {
		const uint8_t data[1] {mode};

		if (!writeFrame(0x01, data, 1)) {
			return;
		}

		_last_mode = mode;
		_last_status = 0xFF; // 进入状态模式或心跳重发后，必须同步子状态
		_last_tx = now;
	}

	// 一般模式下再补一帧子状态。
	// 心跳到期时也要重发：灯板可能中途掉电重启，只发模式帧会让它一直停在"启动红灯"，
	// 而 PX4 这边因为状态没变不会再发 CMD 0x02。
	if (mode == led_panel::ModeStatus
	    && (status != _last_status || code != _last_code || flags != _last_flags)) {
		// LEN = 3：子状态 / 错误编号 / 运行时标志
		const uint8_t data[3] {status, code, flags};

		if (writeFrame(0x02, data, 3)) {
			_last_status = status;
			_last_code = code;
			_last_flags = flags;
		}
	}
}

void LedPanel::Run()
{
	if (should_exit()) {
		ScheduleClear();
		closeSerial();
		exit_and_cleanup();
		return;
	}

	if (_parameter_update_sub.updated()) {
		parameter_update_s update;
		_parameter_update_sub.copy(&update);
		updateParams();
		parametersUpdated();
	}

	_manual_sub.update(&_manual);
	_status_sub.update(&_status);
	_battery_sub.update(&_battery);
	_estimator_flags_sub.update(&_estimator_flags);
	_local_pos_sub.update(&_local_pos);

	// 关闭时不占用串口，把 TX8 还给 MAVLink
	if (_param_en.get() <= 0) {
		closeSerial();
		return;
	}

	const hrt_abstime now = hrt_absolute_time();

	if (_fd < 0) {
		// 重连节流，避免每 100 ms 刷一条错误
		if (_last_open_attempt == 0 || now - _last_open_attempt > 1_s) {
			_last_open_attempt = now;
			openSerial();
		}

		if (_fd < 0) {
			return;
		}
	}

	if (_start_time == 0) {
		_start_time = now;
	}

	_category = selectedCategory();
	_sub = selectedSub();
	const uint8_t mode = selectedMode();
	uint8_t status = led_panel::StatusBoot;
	uint8_t code = led_panel::ErrorNone;
	uint8_t flags = led_panel::FlagNone;

	// 自检灯语只在「灯语类别」下启用：主拨杆不在灯语档时直接跳过启动序列，
	// 之后再拨回来也不会补跑。
	if (mode != led_panel::ModeStatus) {
		_boot_done = true;

	} else if (!_boot_done) {
		const hrt_abstime elapsed = now - _start_time;

		if (_param_selftest.get() <= 0) {
			_boot_done = true;

		} else if (elapsed < kBootRedUs) {
			pushState(led_panel::ModeStatus, led_panel::StatusBoot, led_panel::ErrorNone, led_panel::FlagNone);
			return;

		} else if (elapsed < kBootSelftestUs) {
			pushState(led_panel::ModeStatus, led_panel::StatusSelftest, led_panel::ErrorNone, led_panel::FlagNone);
			return;

		} else {
			_boot_done = true;
		}
	}

	if (mode == led_panel::ModeStatus) {
		// 灯语类别 + 种类 2 = 不管飞控状态，强制把当前错误编号打成位图（调试用）
		if (_category == led_panel::CatLanguage && _sub == 2) {
			status = led_panel::StatusError;
			code = errorCode();

		} else {
			status = statusSubState(code);
		}

		flags = runtimeFlags();
	}

	pushState(mode, status, code, flags);
}

int LedPanel::task_spawn(int argc, char *argv[])
{
	LedPanel *instance = new LedPanel();

	if (instance) {
		_object.store(instance);
		_task_id = task_id_is_work_queue;
		instance->ScheduleOnInterval(100_ms);
		return PX4_OK;
	}

	return PX4_ERROR;
}

int LedPanel::print_status()
{
	PX4_INFO("port: %s  fd: %d  serial: %" PRId32, kLedPanelPort, _fd, _param_serial.get());
	PX4_INFO("enabled: %" PRId32, _param_en.get());
	PX4_INFO("category switch: ch=%" PRId32 " hi=%" PRId32 " mid=%" PRId32 " lo=%" PRId32 " fixed=%" PRId32,
		 _param_cat_ch.get(), _param_cat_hi.get(), _param_cat_mid.get(), _param_cat_lo.get(), _param_cat.get());
	PX4_INFO("sub switch:      ch=%" PRId32 " hi=%" PRId32 " mid=%" PRId32 " lo=%" PRId32 " fixed=%" PRId32,
		 _param_sub_ch.get(), _param_sub_hi.get(), _param_sub_mid.get(), _param_sub_lo.get(), _param_sub.get());
	PX4_INFO("resolved: category %u sub %u -> mode %u", _category, _sub, selectedMode());
	PX4_INFO("last frame: mode %u status %u code %u flags 0x%02x", _last_mode, _last_status, _last_code,
		 _last_flags);
	PX4_INFO("xy_valid %d  battery warning %u connected %d  armed %d",
		 _local_pos.xy_valid, _battery.warning, _battery.connected,
		 _status.arming_state == vehicle_status_s::ARMING_STATE_ARMED);
	PX4_INFO("frames sent: %" PRIu32 "  errors: %" PRIu32, _tx_count, _tx_errors);
	return 0;
}

int LedPanel::print_usage(const char *reason)
{
	if (reason) {
		PX4_WARN("%s", reason);
	}

	PRINT_MODULE_DESCRIPTION(R"DESCR_STR(
### Description
Status LED panel driver for the CH32V003 light board on the TX8 (UART8) port.

PX4 only decides *what* the board shows; the animation itself (breathing,
sweeps, blink language) runs locally on the CH32V003 at 115200 8N1, so nothing
here is timing critical and the panel keeps working if the link stalls.

Two three-position switches combine into one mode:

  main switch  LED_CAT_CH  picks the category
  sub switch   LED_SUB_CH  picks which variant inside that category

  category  sub 0        sub 1          sub 2
  off       -            -              -
  steady    red          blue           dark
  language  status       channel sweep  forced error bitmap
  police    split        flash          wig-wag

Either channel may be left at 0, in which case LED_CAT / LED_SUB are used
instead, so the module also works with no switches at all. An out-of-range
category falls back to the status light language, since that is the only one
that reports flight state.

Steady red and steady blue outrank every other light language: while they are
selected the board ignores status sub states, the error bitmap and both alarms.

Status mode (mode 7) follows the vehicle:
  boot            all red, static
  self test       outer ring turns blue one by one
  arm ready       outer ring breathes blue, centre red
  armed           all seven blue, static
  error           error number as a 7-bit binary bitmap (LED1 = bit0, lit = red)

Two runtime flags override the sub state:
  position lost   all blue, 2 Hz blink; clears back to steady blue once xy is
                  valid again. Only asserted while armed, and it does not care
                  whether the position comes from VIO, GNSS or optical flow.
  battery low     all red / all blue alternating at 1.67 Hz; highest priority

Requires TX8 to be free: MAV_2_CONFIG defaults to TELEM4 (= UART8), so set
MAV_2_CONFIG = 0 and reboot before using this module.
)DESCR_STR");

	PRINT_MODULE_USAGE_NAME("led_panel", "system");
	PRINT_MODULE_USAGE_COMMAND("start");
	PRINT_MODULE_USAGE_DEFAULT_COMMANDS();

	return 0;
}

extern "C" __EXPORT int led_panel_main(int argc, char *argv[])
{
	return LedPanel::main(argc, argv);
}
