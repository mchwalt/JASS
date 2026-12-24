#pragma once
#include <functional>

// STRING - KARPLUS asks the instrument for one thing: pluck the string now (the PLUCK button).
namespace Modules { struct KarplusPort { std::function<void()> pluck; }; }
