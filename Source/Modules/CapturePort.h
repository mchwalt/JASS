#pragma once

class WaveformCapture;

// OSCILLOSCOPE and SPECTRUM draw what the instrument captured from its output.
namespace Modules { struct CapturePort { WaveformCapture* capture = nullptr; }; }
