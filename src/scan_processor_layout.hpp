#pragma once

// VRU–02. The first three columns are the main controls and beam inputs.
// Each of the other columns pairs a knob, a bipolar amount and its CV jack.
// The readout below the original preset shows the effective number of lines.
constexpr float kScanProcessorPanelWidth = 198.12f;  // 39 HP
constexpr float kScanReadout[4] = {30.96f, 38.1f, 12.f, 5.2f};

#define SCAN_PROCESSOR_LAYOUT(X) \
	X(KNOB, 9.36f, 27.7f, "LIFT", ScanProcessor::LUMA_GAIN_PARAM, 0) \
	X(JACK, 9.36f, 40.7f, "LIFT", ScanProcessor::LUMA_GAIN_INPUT, 0) \
	X(KNOB, 23.16f, 27.7f, "LEVEL", ScanProcessor::INTENSITY_PARAM, 0) \
	X(JACK, 23.16f, 40.7f, "LEVEL", ScanProcessor::INTENSITY_INPUT, 0) \
	X(SMALL, 9.36f, 54.2f, "H POS", ScanProcessor::H_POS_PARAM, 0) \
	X(JACK, 9.36f, 72.5f, "H POS", ScanProcessor::H_POS_INPUT, 0) \
	X(SMALL, 23.16f, 54.2f, "V POS", ScanProcessor::V_POS_PARAM, 0) \
	X(JACK, 23.16f, 72.5f, "V POS", ScanProcessor::V_POS_INPUT, 0) \
	X(MODE, 36.96f, 27.7f, "128 L", ScanProcessor::LINES_PARAM, 0) \
	X(TEXT, 36.96f, 35.1f, "LINES", 0, 3.8f) \
	X(MODE, 36.96f, 54.2f, "0 DEG", ScanProcessor::ROTATE_PARAM, 0) \
	X(MODE, 36.96f, 72.5f, "MONO", ScanProcessor::COLOR_PARAM, 0) \
	X(MODE, 36.96f, 85.5f, "ROWS", ScanProcessor::SWEEP_PARAM, 0) \
	X(MODE, 36.96f, 99.0f, "FLAT", ScanProcessor::SURFACE_PARAM, 0) \
	X(JACK, 9.36f, 85.5f, "X IN", ScanProcessor::DEFLECT_X_INPUT, 0) \
	X(JACK, 23.16f, 85.5f, "Y IN", ScanProcessor::DEFLECT_Y_INPUT, 0) \
	X(JACK, 9.36f, 99.0f, "Z IN", ScanProcessor::Z_INPUT, 0) \
	X(JACK, 23.16f, 99.0f, "BLANK", ScanProcessor::BLANK_INPUT, 0) \
	X(JACK, 9.36f, 118.5f, "BUS IN", ScanProcessor::VIDEO_BUS_INPUT, 0) \
	X(JACK, 23.16f, 118.5f, "LIFT IN", ScanProcessor::LIFT_INPUT, 0) \
	X(LIGHT, 36.96f, 118.5f, "SIG", ScanProcessor::SIGNAL_LIGHT, 0) \
	X(KNOB, 50.76f, 27.7f, "WIDTH", ScanProcessor::H_WIDTH_PARAM, 0) \
	X(TRIM, 50.76f, 40.7f, "AMT", ScanProcessor::H_WIDTH_CV_PARAM, 0) \
	X(JACK, 50.76f, 54.2f, "WIDTH", ScanProcessor::H_WIDTH_INPUT, 0) \
	X(KNOB, 64.56f, 27.7f, "HEIGHT", ScanProcessor::V_HEIGHT_PARAM, 0) \
	X(TRIM, 64.56f, 40.7f, "AMT", ScanProcessor::V_HEIGHT_CV_PARAM, 0) \
	X(JACK, 64.56f, 54.2f, "HEIGHT", ScanProcessor::V_HEIGHT_INPUT, 0) \
	X(SNAP, 78.36f, 27.7f, "COUNT", ScanProcessor::COUNT_PARAM, 0) \
	X(TRIM, 78.36f, 40.7f, "AMT", ScanProcessor::COUNT_CV_PARAM, 0) \
	X(JACK, 78.36f, 54.2f, "COUNT", ScanProcessor::COUNT_INPUT, 0) \
	X(KNOB, 92.16f, 27.7f, "SPOT", ScanProcessor::SPOT_PARAM, 0) \
	X(TRIM, 92.16f, 40.7f, "AMT", ScanProcessor::SPOT_CV_PARAM, 0) \
	X(JACK, 92.16f, 54.2f, "SPOT", ScanProcessor::SPOT_INPUT, 0) \
	X(KNOB, 105.96f, 27.7f, "PERSIST", ScanProcessor::PERSIST_PARAM, 0) \
	X(TRIM, 105.96f, 40.7f, "AMT", ScanProcessor::PERSIST_CV_PARAM, 0) \
	X(JACK, 105.96f, 54.2f, "PERSIST", ScanProcessor::PERSIST_INPUT, 0) \
	X(KNOB, 119.76f, 27.7f, "GLOW", ScanProcessor::GLOW_PARAM, 0) \
	X(TRIM, 119.76f, 40.7f, "AMT", ScanProcessor::GLOW_CV_PARAM, 0) \
	X(JACK, 119.76f, 54.2f, "GLOW", ScanProcessor::GLOW_INPUT, 0) \
	X(KNOB, 133.56f, 27.7f, "Z GAIN", ScanProcessor::Z_INTENSITY_PARAM, 0) \
	X(TRIM, 133.56f, 40.7f, "AMT", ScanProcessor::Z_INTENSITY_CV_PARAM, 0) \
	X(JACK, 133.56f, 54.2f, "Z GAIN", ScanProcessor::Z_INTENSITY_INPUT, 0) \
	X(KNOB, 147.36f, 27.7f, "BLACK", ScanProcessor::BLACK_PARAM, 0) \
	X(TRIM, 147.36f, 40.7f, "AMT", ScanProcessor::BLACK_CV_PARAM, 0) \
	X(JACK, 147.36f, 54.2f, "BLACK", ScanProcessor::BLACK_INPUT, 0) \
	X(KNOB, 161.16f, 27.7f, "GAMMA", ScanProcessor::GAMMA_PARAM, 0) \
	X(TRIM, 161.16f, 40.7f, "AMT", ScanProcessor::GAMMA_CV_PARAM, 0) \
	X(JACK, 161.16f, 54.2f, "GAMMA", ScanProcessor::GAMMA_INPUT, 0) \
	X(KNOB, 174.96f, 27.7f, "SMOOTH", ScanProcessor::SMOOTH_PARAM, 0) \
	X(TRIM, 174.96f, 40.7f, "AMT", ScanProcessor::SMOOTH_CV_PARAM, 0) \
	X(JACK, 174.96f, 54.2f, "SMOOTH", ScanProcessor::SMOOTH_INPUT, 0) \
	X(KNOB, 188.76f, 27.7f, "DETAIL", ScanProcessor::DETAIL_PARAM, 0) \
	X(TRIM, 188.76f, 40.7f, "AMT", ScanProcessor::DETAIL_CV_PARAM, 0) \
	X(JACK, 188.76f, 54.2f, "DETAIL", ScanProcessor::DETAIL_INPUT, 0) \
	X(KNOB, 50.76f, 72.5f, "TILT", ScanProcessor::TILT_PARAM, 0) \
	X(TRIM, 50.76f, 85.5f, "AMT", ScanProcessor::TILT_CV_PARAM, 0) \
	X(JACK, 50.76f, 99.0f, "TILT", ScanProcessor::TILT_INPUT, 0) \
	X(KNOB, 64.56f, 72.5f, "YAW", ScanProcessor::YAW_PARAM, 0) \
	X(TRIM, 64.56f, 85.5f, "AMT", ScanProcessor::YAW_CV_PARAM, 0) \
	X(JACK, 64.56f, 99.0f, "YAW", ScanProcessor::YAW_INPUT, 0) \
	X(KNOB, 78.36f, 72.5f, "ROLL", ScanProcessor::ROLL_PARAM, 0) \
	X(TRIM, 78.36f, 85.5f, "AMT", ScanProcessor::ROLL_CV_PARAM, 0) \
	X(JACK, 78.36f, 99.0f, "ROLL", ScanProcessor::ROLL_INPUT, 0) \
	X(KNOB, 92.16f, 72.5f, "DEPTH", ScanProcessor::DEPTH_PARAM, 0) \
	X(TRIM, 92.16f, 85.5f, "AMT", ScanProcessor::DEPTH_CV_PARAM, 0) \
	X(JACK, 92.16f, 99.0f, "DEPTH", ScanProcessor::DEPTH_INPUT, 0) \
	X(KNOB, 105.96f, 72.5f, "LENS", ScanProcessor::PERSPECTIVE_PARAM, 0) \
	X(TRIM, 105.96f, 85.5f, "AMT", ScanProcessor::PERSPECTIVE_CV_PARAM, 0) \
	X(JACK, 105.96f, 99.0f, "LENS", ScanProcessor::PERSPECTIVE_INPUT, 0) \
	X(KNOB, 119.76f, 72.5f, "DIST", ScanProcessor::DISTANCE_PARAM, 0) \
	X(TRIM, 119.76f, 85.5f, "AMT", ScanProcessor::DISTANCE_CV_PARAM, 0) \
	X(JACK, 119.76f, 99.0f, "DIST", ScanProcessor::DISTANCE_INPUT, 0) \
	X(KNOB, 133.56f, 72.5f, "PIVOT X", ScanProcessor::PIVOT_X_PARAM, 0) \
	X(TRIM, 133.56f, 85.5f, "AMT", ScanProcessor::PIVOT_X_CV_PARAM, 0) \
	X(JACK, 133.56f, 99.0f, "PIVOT X", ScanProcessor::PIVOT_X_INPUT, 0) \
	X(KNOB, 147.36f, 72.5f, "PIVOT Y", ScanProcessor::PIVOT_Y_PARAM, 0) \
	X(TRIM, 147.36f, 85.5f, "AMT", ScanProcessor::PIVOT_Y_CV_PARAM, 0) \
	X(JACK, 147.36f, 99.0f, "PIVOT Y", ScanProcessor::PIVOT_Y_INPUT, 0) \
	X(KNOB, 161.16f, 72.5f, "PIVOT Z", ScanProcessor::PIVOT_Z_PARAM, 0) \
	X(TRIM, 161.16f, 85.5f, "AMT", ScanProcessor::PIVOT_Z_CV_PARAM, 0) \
	X(JACK, 161.16f, 99.0f, "PIVOT Z", ScanProcessor::PIVOT_Z_INPUT, 0) \
	X(KNOB, 174.96f, 72.5f, "PASS", ScanProcessor::TRANSMIT_PARAM, 0) \
	X(TRIM, 174.96f, 85.5f, "AMT", ScanProcessor::TRANSMIT_CV_PARAM, 0) \
	X(JACK, 174.96f, 99.0f, "PASS", ScanProcessor::TRANSMIT_INPUT, 0) \
	X(KNOB, 188.76f, 72.5f, "ANGLE", ScanProcessor::ANGLE_PARAM, 0) \
	X(TRIM, 188.76f, 85.5f, "AMT", ScanProcessor::ANGLE_CV_PARAM, 0) \
	X(JACK, 188.76f, 99.0f, "ANGLE", ScanProcessor::ANGLE_INPUT, 0) \
	X(STEP, 50.76f, 118.5f, "SLOW", ScanProcessor::SLOW_PARAM, 0) \
	X(MODE, 64.56f, 118.5f, "NORM", ScanProcessor::INVERT_PARAM, 0) \
	X(MODE, 78.36f, 118.5f, "UNI", ScanProcessor::BIPOLAR_PARAM, 0) \
	X(MODE, 92.16f, 118.5f, "WRAP", ScanProcessor::SAMPLE_PARAM, 0) \
	X(SW3, 105.96f, 118.5f, "VISIBILITY|CLEAR|HIDE|VEIL", ScanProcessor::VISIBILITY_PARAM, 14.6f) \
	X(MODE, 119.76f, 118.5f, "FRAME", ScanProcessor::TIMED_PARAM, 0) \
	X(SMALL, 133.56f, 118.5f, "R TIME", ScanProcessor::R_TIME_PARAM, 0) \
	X(SMALL, 147.36f, 118.5f, "G TIME", ScanProcessor::G_TIME_PARAM, 0) \
	X(SMALL, 161.16f, 118.5f, "B TIME", ScanProcessor::B_TIME_PARAM, 0) \
	X(OUT, 174.96f, 118.5f, "BUS 1", ScanProcessor::VIDEO_BUS_OUTPUT, 12.f) \
	X(OUT, 188.76f, 118.5f, "BUS 2", ScanProcessor::VIDEO_BUS_2_OUTPUT, 12.f) \
	X(RULE, 3.8f, 61.3f, "", 0, 194.32f) \
	X(RULE, 3.8f, 106.6f, "", 0, 194.32f)
