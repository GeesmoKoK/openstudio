#pragma once
#include <QWidget>
#include "core/app_context.h"

namespace tram {
QWidget* createMixer(AppContext*, QWidget* parent = nullptr);
}
