#pragma once
#include "cabingain.h"
#include "plots/modelplots.h"   // PlotRangeSettings
#include <QList>
#include <QString>
#include <functional>
#include <optional>

class QPaintDevice;
class QWidget;
class DriverDatabase;
struct BoxModel;

struct PdfReportOptions {
    QString    projectName;       ///< Used for the report title and default filename stem.
    QList<int> selectedIndices;   ///< Indices into the models list to include.
    double     appliedPower = 1.0;///< Watts to pass to power-aware plots (SPL, Voltage, Excursion, Port Velocity).
    bool       perDriverMode = false; ///< Mirror of the on-screen Per-Driver toggle.

    /// In-cabin correction active on the SPL tab, if any, and its name — so the
    /// report's SPL plot is the one on screen.
    std::optional<cabingain::CabinEnv> cabin;
    QString    cabinName;
    /// Fixed Y-axis ranges set in the app; unset axes auto-range.
    PlotRangeSettings ranges;
};

class PdfReport {
public:
    /// Ask which models to include and where to save, then write the report.
    /// Returns true on success, false on cancel or I/O error.
    /// Shows its own QMessageBox on failure.
    static bool exportToFile(QWidget* parent,
                             const QList<BoxModel>& models,
                             const PdfReportOptions& opts,
                             DriverDatabase* db);

    /// Write the report for `models` (all of them, in order) to `path`.
    /// No dialogs; returns false if the file could not be written.
    static bool writeReport(const QString& path,
                            const QList<BoxModel>& models,
                            const PdfReportOptions& opts);

    /// Lay the report out for `device` and paint it page by page, calling
    /// `newPage` between pages. Returns the page count. The device's size is
    /// the printable area and its logical DPI sets the scale, so the same
    /// code drives the PDF writer and an image for previews/tests.
    static int paintReport(QPaintDevice* device,
                           const std::function<void()>& newPage,
                           const QList<BoxModel>& models,
                           const PdfReportOptions& opts);

    /// The report body as the HTML subset QTextDocument renders (plots are
    /// referenced as plot://… resources). Exposed for tests.
    static QString reportHtml(const QList<BoxModel>& models,
                              const PdfReportOptions& opts,
                              int plotCssWidth = 640);
};
