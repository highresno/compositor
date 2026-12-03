#pragma once

#include <functional>

class QWidget;

namespace pe {

class EditorSession;

// Image › Canvas Size…, Image Size… and Trim… (CanvasSizeSheet.swift, ImageSizeSheet.swift, TrimSheet.swift). Each asks,
// then applies as one undo step; Cancel changes nothing.
void showCanvasSizeDialog(QWidget* parent, EditorSession* session);
void showImageSizeDialog(QWidget* parent, EditorSession* session);
void showTrimDialog(QWidget* parent, EditorSession* session);
// View › Grid Settings… (GridSettingsSheet.swift): every change shows on the canvas at once; Cancel puts back what was
// there. `saved` runs after OK.
void showGridSettingsDialog(QWidget* parent, EditorSession* session, std::function<void()> saved);

} // namespace pe
