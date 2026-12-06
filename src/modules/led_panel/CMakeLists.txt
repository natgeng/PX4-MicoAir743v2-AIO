px4_add_module(
	MODULE modules__led_panel
	MAIN led_panel
	STACK_MAIN 1536
	SRCS
		LedPanel.cpp
		LedPanel.hpp
	DEPENDS
		px4_work_queue
		mathlib
	)
