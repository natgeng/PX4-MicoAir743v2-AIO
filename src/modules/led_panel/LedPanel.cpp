/****************************************************************************
 * led_panel 主模块
 *
 * 这个文件只做四件事：
 *   1. 决定「灯板该显示哪种模式」——拨杆优先，否则用参数
 *   2. 在一般模式（mode 7）下判断子状态：启动 / 自检 / 可解锁 / 已解锁 / 禁止解锁
 *   3. 把状态打包成 7 字节以内的帧，从 TX8（UART8）发给 CH32V003
 *   4. 状态不变时按 2 s 心跳重发，让灯板的 3 s 失联看门狗不至于误判
 ****************************************************************************/
#include "LedPanel.hpp"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>

#include <mathlib/mathlib.h>

using namespace time_literals;

// 启动序列的时间轴（灯板自己也有节拍，这里只负责切状态）
static constexpr hrt_abstime kBootRedUs     = 300_ms;
static constexpr hrt_abstime kBootSelftestUs = 1700_ms;

// 状态不变时的重发周期，必须小于灯板 3 s 的失联超时
static constexpr hrt_abstime kHeartbeatUs   = 2_s;

LedPanel::LedPanel() :
	ModuleParams(nullptr),
	ScheduledWorkItem(MODULE_NAME, px4::wq_configurations::lp_default)
{
}

LedPanel::~LedPanel()
{
	closeSerial();
}

void LedPanel::parametersUpdated()
{
	// 串口号或使能状态变了，重新开一次
	const int32_t index = math::constrain(_param_serial.get(), static_cast<int32_t>(0), static_cast<int32_t>(7));

	if (index != _serial_index) {
		closeSerial();
		_last_mode = 0xFF;
		_last_status = 0xFF;
	}
}

bool LedPanel::openSerial()
{
	const int32_t index = math::constrain(_param_serial.get(), static_cast<int32_t>(0), static_cast<int32_t>(7));

	if (index != _serial_index) {
		snprintf(_port, sizeof(_port), "/dev/ttyS%" PRId32, index);
		_serial_index = static_cast<uint8_t>(index);
	}

	// 用 O_RDWR：NuttX 的部分串口驱动对只写打开不友好，而 UART8 的 RX 脚本来就在
	_fd = ::open(_port, O_RDWR | O_NOCTTY);

	if (_fd < 0) {
		const int err = errno;

		if (!_open_warned) {
			_open_warned = true;
			PX4_ERR("open %s failed (%d). TX8 is UART8; if MAVLink still owns it set MAV_2_CONFIG=0",
				_port, err);
		}

		return false;
	}

	// 115200 8N1，和灯板固件一致
	termios uart_config{};
	tcgetattr(_fd, &uart_config);

	uart_config.c_oflag &= ~ONLCR;         // 不要自动补 CR
	uart_config.c_cflag &= ~CSIZE;
	uart_config.c_cflag |= CS8;            // 8 数据位
	uart_config.c_cflag &= ~PARENB;        // 无校验
	uart_config.c_cflag &= ~CSTOPB;        // 1 停止位
	uart_config.c_cflag |= (CLOCAL | CREAD);

	cfsetispeed(&uart_config, B115200);
	cfsetospeed(&uart_config, B115200);

	if (tcsetattr(_fd, TCSANOW, &uart_config) < 0) {
		PX4_ERR("failed to configure %s", _port);
		closeSerial();
		return false;
	}

	_open_warned = false;
	_last_mode = 0xFF;
	_last_status = 0xFF;
	PX4_INFO("led panel on %s", _port);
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

// 拨杆位置 -> 模式；未配置通道或遥控失效时退回参数里的固定模式
uint8_t LedPanel::selectedMode() const
{
	const int32_t channel = _param_rc_ch.get();

	if (channel <= 0 || !_manual.valid) {
		return static_cast<uint8_t>(math::constrain(_param_mode.get(), static_cast<int32_t>(0),
				static_cast<int32_t>(led_panel::kMaxMode)));
	}

	const float aux = auxValue(static_cast<uint8_t>(channel));

	int32_t mode = _param_pos_mid.get();

	if (aux > 0.33f) {
		mode = _param_pos_hi.get();

	} else if (aux < -0.33f) {
		mode = _param_pos_lo.get();
	}

	return static_cast<uint8_t>(math::constrain(mode, static_cast<int32_t>(0),
			static_cast<int32_t>(led_panel::kMaxMode)));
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

// 不允许解锁时，尽量给一个能让用户直接动手的原因码
uint8_t LedPanel::denyReason() const
{
	if (!_manual.valid) {
		return led_panel::ReasonRc;
	}

	if (!_battery.connected || _battery.warning != battery_status_s::WARNING_NONE) {
		return led_panel::ReasonBattery;
	}

	if (!_estimator_flags.cs_tilt_align || !_estimator_flags.cs_yaw_align) {
		return led_panel::ReasonEstimator;
	}

	return led_panel::ReasonOther;
}

uint8_t LedPanel::statusSubState(uint8_t &reason) const
{
	reason = led_panel::ReasonNone;

	if (_status.arming_state == vehicle_status_s::ARMING_STATE_ARMED) {
		return led_panel::StatusArmed;
	}

	if (_status.pre_flight_checks_pass) {
		return led_panel::StatusArmReady;
	}

	reason = denyReason();
	return led_panel::StatusDenied;
}

void LedPanel::pushState(uint8_t mode, uint8_t status, uint8_t reason)
{
	const hrt_abstime now = hrt_absolute_time();
	const bool heartbeat_due = (_last_tx == 0) || (now - _last_tx > kHeartbeatUs);
	bool sent = false;

	// 模式帧：变化时发，或心跳到期时重发（灯板靠它重置失联看门狗）
	if (mode != _last_mode || heartbeat_due) {
		const uint8_t data[1] {mode};

		if (writeFrame(0x01, data, 1)) {
			_last_mode = mode;
			sent = true;
		}
	}

	// 一般模式下再补一帧子状态。
	// 心跳到期时也要重发：灯板可能中途掉电重启，只发模式帧会让它一直停在"启动红灯"，
	// 而 PX4 这边因为状态没变不会再发 CMD 0x02。
	if (mode == led_panel::ModeStatus
	    && (status != _last_status || reason != _last_reason || heartbeat_due)) {
		const uint8_t data[2] {status, reason};

		if (writeFrame(0x02, data, 2)) {
			_last_status = status;
			_last_reason = reason;
			sent = true;
		}
	}

	if (sent) {
		_last_tx = now;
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

	if (_start_time == 0) {
		_start_time = hrt_absolute_time();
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

	uint8_t mode = led_panel::ModeOff;
	uint8_t status = led_panel::StatusBoot;
	uint8_t reason = led_panel::ReasonNone;

	// 启动序列优先于拨杆：先红灯，再扫灯，然后才交给拨杆/参数
	if (!_boot_done) {
		const hrt_abstime elapsed = now - _start_time;

		if (_param_selftest.get() <= 0) {
			_boot_done = true;

		} else if (elapsed < kBootRedUs) {
			pushState(led_panel::ModeStatus, led_panel::StatusBoot, led_panel::ReasonNone);
			return;

		} else if (elapsed < kBootSelftestUs) {
			pushState(led_panel::ModeStatus, led_panel::StatusSelftest, led_panel::ReasonNone);
			return;

		} else {
			_boot_done = true;
		}
	}

	mode = selectedMode();

	if (mode == led_panel::ModeStatus) {
		status = statusSubState(reason);
	}

	pushState(mode, status, reason);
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
	PX4_INFO("port: %s  fd: %d  serial: %" PRId32, _port, _fd, _param_serial.get());
	PX4_INFO("enabled: %" PRId32 "  rc channel: %" PRId32 "  fixed mode: %" PRId32,
		 _param_en.get(), _param_rc_ch.get(), _param_mode.get());
	PX4_INFO("switch: hi=%" PRId32 " mid=%" PRId32 " lo=%" PRId32,
		 _param_pos_hi.get(), _param_pos_mid.get(), _param_pos_lo.get());
	PX4_INFO("last frame: mode %u status %u reason %u", _last_mode, _last_status, _last_reason);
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

Three switch positions map to three modes, defaulting to
hi = red steady, mid = status, lo = blue steady. The two end positions can be
replaced by the police patterns from the ground station.

Status mode (mode 7) follows the vehicle:
  boot            all red, static
  self test       outer ring turns blue one by one
  arm ready       outer ring breathes blue, centre red
  armed           centre blue
  denied          red blink language, number of blinks = reason code

Requires TX8 to be free: MAV_2_CONFIG defaults to TELEM4 (= UART8), so set
MAV_2_CONFIG = 0 before using this module.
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
