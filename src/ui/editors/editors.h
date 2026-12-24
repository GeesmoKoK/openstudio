#pragma once
#include <QWidget>
#include "core/app_context.h"

namespace tram {
QWidget* createEditorPanel(AppContext*, QWidget* parent = nullptr);  // follows AppContext::openEditor
}
