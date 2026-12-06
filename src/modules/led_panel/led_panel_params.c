/****************************************************************************
 * led_panel 参数
 *
 * 模式号两侧共享，改这里必须同步改灯板固件（firmware/main.c）的 MODE_* 常量：
 *   0 关闭          1 红常亮        2 蓝常亮
 *   3 警灯·对分     4 警灯·全闪     5 警灯·双闪
 *   6 通道自检点名  7 一般模式（由 PX4 驱动）
 *
 * 拨杆分两层，组合出最终模式：
 *   主拨杆 LED_CAT_CH  -> 类别（常亮 / 灯语 / 警灯）
 *   副拨杆 LED_SUB_CH  -> 该类别里的第几种
 *
 *   类别      种类 0      种类 1        种类 2
 *   0 关闭    -           -             -
 *   1 常亮    红常亮      蓝常亮        全灭
 *   2 灯语    状态灯语    通道自检点名  强制错误位图
 *   3 警灯    对分        全闪          双闪 wig-wag
 *
 * 任一通道填 0 就改用对应的固定参数（LED_CAT / LED_SUB），
 * 所以两个拨杆都不接也能跑。
 *
 * 优先级约定：
 *   红常亮 / 蓝常亮高于一切灯语 —— 只有这两档能压过状态灯语、错误位图和两个告警。
 *   上电自检灯语只在「灯语类别」下启用。
 ****************************************************************************/

/**
 * 启用灯板
 *
 * 置 0 时模块关闭串口，把 TX8 还给 MAVLink（MAV_2_CONFIG）。
 *
 * 默认 0：灯板是附加功能，不装灯板时不应该因为它去碰串口、刷错误日志。
 * 要用灯板时：MAV_2_CONFIG=0（把 TX8 让出来）+ LED_EN=1。
 *
 * @boolean
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_EN, 0);

/**
 * 灯板串口
 *
 * 只接受 7（/dev/ttyS7 = UART8 = 微空 v2-AIO-35A 的 TX8/RX8）。
 * 填其它值模块会拒绝打开并报错：那些口是 TELEM / GPS / RC，
 * 被灯板以 O_RDWR 占掉会让 MAVLink 或 GPS 起不来。
 *
 * @min 0
 * @max 7
 * @value 7 TX8 / UART8 (only supported value)
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_SERIAL, 7);

/**
 * 主拨杆通道（选类别）
 *
 * 0 = 不接拨杆，使用 LED_CAT 固定类别；
 * 1..6 = 使用 manual_control_setpoint 的 aux1..aux6。
 *
 * 三档判定：> 0.33 上档，< -0.33 下档，其余中档。
 *
 * @min 0
 * @max 6
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_CAT_CH, 0);

/**
 * 主拨杆上档的类别
 *
 * 默认 1 = 常亮（配合副拨杆选红 / 蓝 / 全灭）。
 *
 * @min 0
 * @max 3
 * @value 0 关闭
 * @value 1 常亮（红 / 蓝 / 全灭）
 * @value 2 灯语（状态灯语 / 通道自检 / 错误位图）
 * @value 3 警灯（对分 / 全闪 / 双闪）
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_CAT_HI, 1);

/**
 * 主拨杆中档的类别
 *
 * 默认 2 = 灯语，也就是显示无人机状态的那一档。
 *
 * @min 0
 * @max 3
 * @value 0 关闭
 * @value 1 常亮（红 / 蓝 / 全灭）
 * @value 2 灯语（状态灯语 / 通道自检 / 错误位图）
 * @value 3 警灯（对分 / 全闪 / 双闪）
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_CAT_MID, 2);

/**
 * 主拨杆下档的类别
 *
 * 默认 3 = 警灯。
 *
 * @min 0
 * @max 3
 * @value 0 关闭
 * @value 1 常亮（红 / 蓝 / 全灭）
 * @value 2 灯语（状态灯语 / 通道自检 / 错误位图）
 * @value 3 警灯（对分 / 全闪 / 双闪）
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_CAT_LO, 3);

/**
 * 固定类别（主拨杆未接或遥控信号无效时）
 *
 * 默认 2 = 灯语。填了 0..3 以外的值会退回灯语，
 * 因为那是唯一会报告飞行状态的一档。
 *
 * @min 0
 * @max 3
 * @value 0 关闭
 * @value 1 常亮
 * @value 2 灯语
 * @value 3 警灯
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_CAT, 2);

/**
 * 副拨杆通道（选类别内的种类）
 *
 * 0 = 不接拨杆，使用 LED_SUB 固定种类；
 * 1..6 = 使用 manual_control_setpoint 的 aux1..aux6。
 *
 * 判定阈值与主拨杆相同。同一个通道可以同时给主、副拨杆用，
 * 但那样两档会互相锁死，一般不要这么配。
 *
 * @min 0
 * @max 6
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_SUB_CH, 0);

/**
 * 副拨杆上档的种类
 *
 * 种类是「类别内的序号」，不是模式号，所以同一组参数在三个类别下都有意义：
 * 常亮=红，灯语=状态灯语，警灯=对分。
 *
 * @min 0
 * @max 2
 * @value 0 常亮:红 / 灯语:状态灯语 / 警灯:对分
 * @value 1 常亮:蓝 / 灯语:通道自检 / 警灯:全闪
 * @value 2 常亮:全灭 / 灯语:强制错误位图 / 警灯:双闪
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_SUB_HI, 0);

/**
 * 副拨杆中档的种类
 *
 * 默认 1：常亮=蓝，灯语=通道自检点名，警灯=全闪。
 *
 * @min 0
 * @max 2
 * @value 0 常亮:红 / 灯语:状态灯语 / 警灯:对分
 * @value 1 常亮:蓝 / 灯语:通道自检 / 警灯:全闪
 * @value 2 常亮:全灭 / 灯语:强制错误位图 / 警灯:双闪
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_SUB_MID, 1);

/**
 * 副拨杆下档的种类
 *
 * 默认 2：常亮=全灭，灯语=强制错误位图，警灯=双闪 wig-wag。
 *
 * @min 0
 * @max 2
 * @value 0 常亮:红 / 灯语:状态灯语 / 警灯:对分
 * @value 1 常亮:蓝 / 灯语:通道自检 / 警灯:全闪
 * @value 2 常亮:全灭 / 灯语:强制错误位图 / 警灯:双闪
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_SUB_LO, 2);

/**
 * 固定种类（副拨杆未接或遥控信号无效时）
 *
 * 默认 0 = 各类别里的第一种。填 0..2 以外的值按 0 处理。
 *
 * @min 0
 * @max 2
 * @value 0 常亮:红 / 灯语:状态灯语 / 警灯:对分
 * @value 1 常亮:蓝 / 灯语:通道自检 / 警灯:全闪
 * @value 2 常亮:全灭 / 灯语:强制错误位图 / 警灯:双闪
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_SUB, 0);

/**
 * 上电自检
 *
 * 1 = 启动时先全红 0.3 s，再让外圈 6 颗依次变蓝，然后才交给拨杆。
 * 0 = 跳过，直接按拨杆显示。
 *
 * 只在主拨杆落在「灯语类别」时才会跑；
 * 开机时主拨杆在其它类别，或灯语类别下选了通道自检，都会直接跳过。
 *
 * @boolean
 * @group LED Panel
 */
PARAM_DEFINE_INT32(LED_SELFTEST, 1);
