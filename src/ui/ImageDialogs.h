#pragma once

class QWidget;

namespace pe {

class EditorSession;

// Image › Canvas Size…, Image Size… and Trim… (CanvasSizeSheet.swift, ImageSizeSheet.swift, TrimSheet.swift). Each asks,
// then applies as one undo step; Cancel changes nothing.
void showCanvasSizeDialog(QWidget* parent, EditorSession* session);
void showImageSizeDialog(QWidget* parent, EditorSession* session);
void showTrimDialog(QWidget* parent, EditorSession* session);

} // namespace pe
