#pragma once

class QWidget;

namespace mango::blur {

// Asks the compositor to blur what is behind the window (ext-background-effect-v1).
// It does nothing where the protocol is not available, so it is safe to call at any time and often.
void sync(QWidget *window, bool enable);

} // namespace mango::blur
