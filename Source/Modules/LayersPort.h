#pragma once

class LayerSelector;

// LAYERS hands its A / B selector to the instrument: the keys 1 and 2 press its buttons. The module
// builds the component and registers it here (a port goes both ways).
namespace Modules { struct LayersPort { LayerSelector* selector = nullptr; }; }
