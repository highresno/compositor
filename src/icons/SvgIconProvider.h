#pragma once

#include "icons/IconProvider.h"

#include <QHash>

namespace pe {

// Icons from a folder of single-color SVGs drawn with "currentColor" (Tabler, Lucide, Phosphor, Heroicons ...).
// The folder's map.json maps each icon name to a file and may set "strokeWidth" for the whole set.
// Switching library: add resources/icons/<set>/ with its SVGs and a map.json, and pass that folder here.
class SvgIconProvider final : public IconProvider {
public:
    explicit SvgIconProvider(QString folder);

    QIcon icon(Icon icon) const override;
    void invalidate() override { cache_.clear(); }

private:
    QString folder_;
    QHash<QString, QString> files_;
    QString strokeWidth_;
    mutable QHash<int, QIcon> cache_;
};

} // namespace pe
