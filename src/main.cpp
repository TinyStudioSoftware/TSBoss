#include "mainwindow.h"
#include "theme.h"
#include <QApplication>
#include <QFont>
#include <QIcon>
#include <QLocale>
#include <QStyleFactory>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    // Numbers read the same everywhere: the fields, the plots, the drawing,
    // the report and the files all use a decimal point. (A comma typed into a
    // field is accepted too, see FlexibleDoubleSpinBox.)
    QLocale::setDefault(QLocale::c());

    app.setApplicationName("TSBoss");
    app.setApplicationDisplayName("TSBoss – T/S Parameter Manager");
    app.setOrganizationName("TSBoss");
    app.setOrganizationDomain("tsboss.local");
    app.setApplicationVersion(TSBOSS_VERSION);   // from CMakeLists.txt

    // Window / taskbar icon — multi-size .ico embedded via resources.qrc.
    app.setWindowIcon(QIcon(":/TSBoss.ico"));

    // Clean base style
    app.setStyle(QStyleFactory::create("Fusion"));

    // Theme is loaded from QSettings; default is Dark.
    Theme::instance().applyToApplication(&app);

    // Default font @ 10pt — same order of preference as Theme::sansStack()
    QFont font;
    font.setFamilies({"IBM Plex Sans", "Segoe UI", "Helvetica Neue", "Noto Sans", "Liberation Sans"});
    font.setStyleHint(QFont::SansSerif);
    font.setPointSize(10);
    app.setFont(font);

    MainWindow w;
    w.show();

    return app.exec();
}
