#include "releasenotes.h"
#include <QDate>
#include <QLocale>
#include <QVersionNumber>
#include <cstdio>

static int g_failures = 0;
static void check(bool cond, const char *msg) {
    if (!cond) { std::printf("FAIL: %s\n", msg); ++g_failures; }
    else       { std::printf("ok:   %s\n", msg); }
}

int main()
{
    const QString version = QStringLiteral(TSBOSS_VERSION);
    const auto &list = releasenotes::all();

    // The reminder this suite exists for: a new version needs an entry.
    check(!list.isEmpty() && list.first().version == version,
          "the newest entry describes the version being built");

    bool ordered = true, dated = true, described = true;
    QDate newer;
    for (int i = 0; i < list.size(); ++i) {
        const auto &r = list[i];
        const QDate d = QLocale::c().toDate(r.date, QStringLiteral("d MMMM yyyy"));
        if (!d.isValid()) dated = false;
        if (r.changes.isEmpty()) described = false;
        if (i > 0) {
            const auto a = QVersionNumber::fromString(list[i - 1].version);
            const auto b = QVersionNumber::fromString(r.version);
            if (!(b < a) || d > newer) ordered = false;
        }
        newer = d;
    }
    check(dated, "every entry has a real date");
    check(described, "every entry says what changed");
    check(ordered, "newest first, by version and by date");

    check(!releasenotes::dateOf(version).isEmpty(), "the running version has a date");
    check(releasenotes::dateOf(QStringLiteral("0.0.1")).isEmpty(), "an unknown version has none");

    const QString html = releasenotes::html(version);
    check(html.count(QStringLiteral("this version")) == 1, "exactly one entry is marked as running");
    check(html.count(QStringLiteral("<h4>")) == list.size(), "every version is listed");
    check(!releasenotes::html(QStringLiteral("0.0.1")).contains(QStringLiteral("this version")),
          "an unknown version marks nothing");

    if (g_failures) std::printf("\n%d FAILURE(S)\n", g_failures);
    else            std::printf("\nAll releasenotes tests passed.\n");
    return g_failures;
}
