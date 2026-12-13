#pragma once
#include <string>

#include <entt/signal/dispatcher.hpp>

namespace eng {

/// Queued events, delivered once per frame before updates.
/// Subscribe: `app.events().sink<WindowResized>().connect<&MyLayer::onResize>(*this);`
/// Publish:   `app.events().enqueue(MyEvent{...});` (or trigger() for immediate delivery).
using EventBus = entt::dispatcher;

struct WindowResized {
    int width;
    int height;
};

struct FileDropped {
    std::string path;
};

} // namespace eng
