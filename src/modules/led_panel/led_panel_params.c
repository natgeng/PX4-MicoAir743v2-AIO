/****************************************************************************
 * led_panel 参数
 *
 * 模式号两侧共享，改这里必须同步改灯板固件（firmware/main.c）的 kMode* 常量：
 *   0 关闭          1 红常亮        2 蓝常亮
 *   3 警灯·对分     4 警灯·全闪     5 警灯·双闪
 *   6 旧版自检扫灯  7 一般模式（由 PX4 驱动）
 ****************************************************************************/

/**
 * 启用灯板
 *
 * 置 0 时模块关闭串口，把 TX8 还给 MAVLink（MAV_2_CONFIG）。
 *
 * @boolean
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_EN, 1);

/**
 * 灯板串口
 *
 * 0..7 对应 /dev/ttyS0../dev/ttyS7。
 * 微空 v2-AIO-35A 的 TX8/RX8 是 UART8 = /dev/ttyS7。
 *
 * @min 0
 * @max 7
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_SERIAL, 7);

/**
 * 拨杆通道
 *
 * 0 = 不接拨杆，使用 LED_MODE 固定模式；
 * 1..6 = 使用 manual_control_setpoint 的 aux1..aux6。
 *
 * 三档判定：> 0.33 高位，< -0.33 低位，其余中位。
 *
 * @min 0
 * @max 6
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_RC_CH, 0);

/**
 * 固定模式（拨杆关闭时）
 *
 * 0 关闭 / 1 红常亮 / 2 蓝常亮 / 3 警灯对分 / 4 警灯全闪 / 5 警灯双闪 / 6 旧自检 / 7 一般模式
 *
 * @min 0
 * @max 7
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_MODE, 7);

/**
 * 高位模式（拨杆拨到上）
 *
 * 默认 1 = 红常亮。地面站可改成 3/4/5 换成警灯。
 *
 * @min 0
 * @max 7
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_POS_HI, 1);

/**
 * 中位模式（拨杆拨到中）
 *
 * 默认 7 = 一般模式（显示无人机状态）。
 *
 * @min 0
 * @max 7
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_POS_MID, 7);

/**
 * 低位模式（拨杆拨到下）
 *
 * 默认 2 = 蓝常亮。地面站可改成 3/4/5 换成警灯。
 *
 * @min 0
 * @max 7
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_POS_LO, 2);

/**
 * 上电自检
 *
 * 1 = 启动时先全红 0.3 s，再让外圈 6 颗依次变蓝，然后才交给拨杆。
 * 0 = 跳过，直接按拨杆显示。
 *
 * @boolean
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_SELFTEST, 1);
