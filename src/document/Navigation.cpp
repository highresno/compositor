#include "document/Navigation.h"

#include <QSettings>

#include <cmath>

namespace pe {

namespace Navigation {

namespace {
// Read once, then kept in step with setPreset(), so a wheel event doesn't read the settings.
NavigationPreset& cached() {
    static NavigationPreset value =
        QSettings().value(QLatin1String(settingsKey)).toString() == id(NavigationPreset::Blender) ? NavigationPreset::Blender
                                                                                                    : NavigationPreset::Standard;
    return value;
}
} // namespace

NavigationPreset preset() { return cached(); }

void setPreset(NavigationPreset value) {
    cached() = value;
    QSettings().setValue(QLatin1String(settingsKey), id(value));
}

QString id(NavigationPreset value) {
    return value == NavigationPreset::Blender ? QStringLiteral("Blender") : QStringLiteral("Standard");
}

Wheel wheel(NavigationPreset value, Qt::KeyboardModifiers modifiers, bool touchpad) {
    const bool ctrl = modifiers & Qt::ControlModifier, alt = modifiers & Qt::AltModifier, shift = modifiers & Qt::ShiftModifier;
    if (value == NavigationPreset::Standard || touchpad) {
        // A touchpad swipe scrolls with either preset, as in Blender; Ctrl (or Alt) with it zooms.
        if (ctrl || alt) return Wheel::Zoom;
        return shift ? Wheel::ScrollAcross : Wheel::Scroll;
    }
    if (ctrl) return Wheel::ScrollAcross;
    if (shift) return Wheel::Scroll;
    return Wheel::Zoom;
}

MiddleDrag middleDrag(NavigationPreset value, Qt::KeyboardModifiers modifiers) {
    if (value == NavigationPreset::Blender && (modifiers & Qt::ControlModifier)) return MiddleDrag::Zoom;
    return MiddleDrag::Pan;
}

double dragZoom(double startZoom, double dx, double dy) {
    return startZoom * std::pow(2.0, (dx - dy) / 100.0);
}

Key key(NavigationPreset value, int key, Qt::KeyboardModifiers modifiers) {
    if (value != NavigationPreset::Blender) return {};
    const bool keypad = modifiers & Qt::KeypadModifier;
    const Qt::KeyboardModifiers held = modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier | Qt::MetaModifier);
    if (held & (Qt::AltModifier | Qt::MetaModifier)) return {};
    const bool ctrl = held & Qt::ControlModifier;
    // Ctrl with + and - is the menus' Zoom In and Out; plain keys (Shift makes + on some layouts) are ours.
    if (!ctrl) {
        if (key == Qt::Key_Plus || key == Qt::Key_Equal) return {Key::Action::ZoomIn};
        if (key == Qt::Key_Minus) return {Key::Action::ZoomOut};
        if (key == Qt::Key_Home && !(held & Qt::ShiftModifier)) return {Key::Action::FrameAll};
        if (keypad && (key == Qt::Key_Period || key == Qt::Key_Comma) && !(held & Qt::ShiftModifier))
            return {Key::Action::FrameSelected};
    }
    if (keypad && !(held & Qt::ShiftModifier)) {
        // Numpad 1, 2, 4, 8: 1:1 up to 8:1; with Ctrl 1:2, 1:4, 1:8.
        double factor = 0;
        if (key == Qt::Key_1 && !ctrl) factor = 1;
        if (key == Qt::Key_2) factor = 2;
        if (key == Qt::Key_4) factor = 4;
        if (key == Qt::Key_8) factor = 8;
        if (factor > 0) return {Key::Action::ZoomTo, ctrl ? 1 / factor : factor};
    }
    return {};
}

} // namespace Navigation

} // namespace pe
