#pragma once
#include "boxmodel.h"
#include "diagrams/diagrampainter.h"
#include <QColor>

// To-scale side section of a model's enclosure, for every enclosure type.
//
// What is drawn, and what is assumed (the box's proportions — TSBoss only
// knows its volume), lives in enclosuregeometry.h; this file only renders
// that layout through DiagramPainter. The front of the speaker is on the left.

struct EnclosureDrawOptions {
    /// How much is drawn around the section itself.
    enum class Detail {
        Thumbnail,   ///< the section and its volume — nothing else (report thumbnails)
        Section,     ///< + air paths, port clearance, chamber and driver labels
        Full,        ///< + outer dimensions, port sizes, findings and the assumption note
    };
    QColor accent;                    ///< model colour: tints the cone; invalid = neutral
    Detail detail = Detail::Full;
    double maxScale = 0.0;            ///< pixels per metre at most; 0 = fill the area
};

void drawEnclosure(DiagramPainter &d, const BoxModel &m, const EnclosureDrawOptions &opt = {});

/// Pixels per metre drawEnclosure would use for this model in this area (0 when
/// it draws nothing). Lets several drawings share one scale, so their sizes
/// compare: take the smallest and pass it back as `maxScale`.
double enclosureScale(DiagramPainter &d, const BoxModel &m, const EnclosureDrawOptions &opt = {});
