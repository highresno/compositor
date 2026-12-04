#pragma once

#include <QString>

namespace pe {

// The product's name and the strings tied to it. Read from resources/brand/brand.json, so renaming the app
// means editing that file (and the icon) and nothing else. Code never spells the product name.
struct Brand {
    QString displayName;
    QString organization;
    QString untitledDocument;
    QString settingsKey;
    QString updateFeed; // The appcast Help › Check for Updates reads; empty when this build has none.

    static const Brand& current();
};

} // namespace pe
