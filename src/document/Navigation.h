#pragma once

#include <QString>
#include <Qt>

namespace pe {

// How the mouse and keys move around the canvas, picked in Settings › General › Canvas Navigation.
// Standard follows the original and Windows apps: the wheel scrolls, Ctrl+wheel zooms, the middle button pans.
// Blender follows Blender's 2D editors: the wheel zooms about the pointer, Ctrl+wheel and Shift+wheel scroll across
// and down, middle-drag pans, Ctrl+middle-drag zooms, Home frames the canvas, numpad . frames the selection,
// numpad +/- step the zoom and numpad 1, 2, 4, 8 (Ctrl for 1:2, 1:4, 1:8) pick a zoom.
enum class NavigationPreset { Standard, Blender };

namespace Navigation {

inline constexpr const char* settingsKey = "canvas/navigation";

NavigationPreset preset(); // The saved choice; Standard when there is none.
void setPreset(NavigationPreset preset);
QString id(NavigationPreset preset); // "Standard", "Blender": as saved.

// What a turn of the wheel (or a two-finger swipe on a touchpad) does.
enum class Wheel { Zoom, Scroll, ScrollAcross };
Wheel wheel(NavigationPreset preset, Qt::KeyboardModifiers modifiers, bool touchpad);

// What dragging with the middle button does.
enum class MiddleDrag { Pan, Zoom };
MiddleDrag middleDrag(NavigationPreset preset, Qt::KeyboardModifiers modifiers);

// The zoom a Ctrl+middle-drag reaches from `startZoom` after moving `dx`, `dy` view pixels: right and up zoom in,
// doubling about every 100 pixels.
double dragZoom(double startZoom, double dx, double dy);

// A view key of the Blender preset.
struct Key {
    enum class Action { None, ZoomIn, ZoomOut, FrameAll, FrameSelected, ZoomTo } action = Action::None;
    double zoom = 1; // For ZoomTo.
};
Key key(NavigationPreset preset, int key, Qt::KeyboardModifiers modifiers);

} // namespace Navigation

} // namespace pe
