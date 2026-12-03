#define VIGILANT_TESTING
#include "../main.cpp"
#include <QtTest>
#include <QTemporaryDir>

namespace {

bool writeThemeFile(const QString &path, const QByteArray &content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
}

QColor sampleOpaquePixel(const QPixmap &pixmap) {
    const QImage image = pixmap.toImage().convertToFormat(QImage::Format_ARGB32);
    QColor best;
    int maxAlpha = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor c = image.pixelColor(x, y);
            if (c.alpha() > maxAlpha) {
                maxAlpha = c.alpha();
                best = QColor(c.red(), c.green(), c.blue());
            }
        }
    }
    return maxAlpha >= 180 ? best : QColor();
}

bool hasTransparentPixel(const QPixmap &pixmap) {
    const QImage image = pixmap.toImage().convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (image.pixelColor(x, y).alpha() == 0) return true;
        }
    }
    return false;
}

const QByteArray kWin2kToml = R"toml(# Windows 2000 "Standard" color scheme.
mode = "light"
accent = "#0a246a"
selection = "#0a246a"
selection_background = "#0a246a"
selection_foreground = "#ffffff"
muted = "#808080"
background = "#ffffff"
dark_background = "#d4d0c8"
darker_background = "#808080"
lighter_background = "#d4d0c8"
foreground = "#000000"
dark_foreground = "#808080"
light_foreground = "#404040"
hyprland_active_border = "rgb(d4d0c8)"
)toml";

const QByteArray kWhiteToml = R"(mode = "light"
accent = "#6e6e6e"
selection = "#c0c0c0"
muted = "#808080"
background = "#ffffff"
dark_background = "#f5f5f5"
darker_background = "#e8e8e8"
lighter_background = "#c0c0c0"
foreground = "#000000"
dark_foreground = "#c0c0c0"
light_foreground = "#000000"
bright_foreground = "#000000"
)";

const QByteArray kCatppuccinLatteToml = R"(mode = "light"
accent = "#1e66f5"
selection = "#ccd0da"
muted = "#acb0be"
background = "#eff1f5"
dark_background = "#e3e4e8"
darker_background = "#d7d8dc"
lighter_background = "#dce0e8"
foreground = "#4c4f69"
dark_foreground = "#9ca0b0"
light_foreground = "#5c5f77"
)";

const QByteArray kMatteBlackToml = R"(mode = "dark"
accent = "#e68e0d"
selection = "#2a2a2a"
muted = "#333333"
background = "#121212"
dark_background = "#0d0d0d"
darker_background = "#090909"
lighter_background = "#1e1e1e"
foreground = "#bebebe"
dark_foreground = "#555555"
light_foreground = "#8a8a8d"
)";

const QByteArray kJadeHorseToml = R"(mode = "dark"
accent = "#8bcbb1"
selection = "#2b5147"
muted = "#64887b"
background = "#142620"
dark_background = "#0f1e19"
darker_background = "#0a1713"
lighter_background = "#203b31"
foreground = "#dfede5"
dark_foreground = "#91ad9f"
light_foreground = "#bed6c9"
)";

} // namespace

class ThemeTest : public QObject {
    Q_OBJECT
private slots:
    void parsesTomlHexVariants() {
        const QByteArray toml =
            "# background = \"#000000\"\r\n"
            "background = \"#ffffff\" # double quoted\r\n"
            "dark_background = '#d4d0c8' # single quoted\n"
            "foreground = #112233 # bare hex\n"
            "muted = #808080\n"
            "mode = \"light\"\n"
            "invalid_short = \"#12345\"\n"
            "invalid_extra = \"#123456\" trailing\n";
        const auto colors = themeColors(toml);
        QCOMPARE(colors.value("background"), QColor("#ffffff"));
        QCOMPARE(colors.value("dark_background"), QColor("#d4d0c8"));
        QCOMPARE(colors.value("foreground"), QColor("#112233"));
        QCOMPARE(colors.value("muted"), QColor("#808080"));
        QVERIFY(!colors.contains("mode"));
        QVERIFY(!colors.contains("invalid_short"));
        QVERIFY(!colors.contains("invalid_extra"));
    }

    void win2kThemeMapping() {
        const ResolvedTheme t = resolveTheme(kWin2kToml);
        QVERIFY(t.isLight);
        QCOMPARE(t.panel, QColor("#d4d0c8"));
        QCOMPARE(t.bg, QColor("#ffffff"));
        QCOMPARE(t.button, QColor("#d4d0c8"));
        QCOMPARE(t.border, QColor("#808080"));
        QCOMPARE(t.selection, QColor("#0a246a"));
        QCOMPARE(t.selectionFg, QColor("#ffffff"));
        QCOMPARE(t.disabled, QColor("#808080"));
        QCOMPARE(t.placeholder, QColor("#808080"));
        QVERIFY(t.altBase.lightnessF() > 0.92 && t.altBase != t.bg);

        const QPalette p = buildThemePalette(t);
        QCOMPARE(p.color(QPalette::Window), QColor("#d4d0c8"));
        QCOMPARE(p.color(QPalette::Base), QColor("#ffffff"));
        QCOMPARE(p.color(QPalette::Button), QColor("#d4d0c8"));
        QCOMPARE(p.color(QPalette::Highlight), QColor("#0a246a"));
        QCOMPARE(p.color(QPalette::HighlightedText), QColor("#ffffff"));
        QCOMPARE(p.color(QPalette::BrightText), QColor("#ffffff"));
        QCOMPARE(p.color(QPalette::ToolTipBase), QColor("#ffffff"));
        QCOMPARE(p.color(QPalette::ToolTipText), QColor("#000000"));
        QCOMPARE(p.color(QPalette::Link), QColor("#0a246a"));
        QCOMPARE(p.color(QPalette::LinkVisited), QColor("#0a246a"));
        QCOMPARE(p.color(QPalette::Light), QColor("#ffffff"));
        QCOMPARE(p.color(QPalette::Mid), QColor("#808080"));
        QCOMPARE(p.color(QPalette::Dark), QColor("#808080"));
        QCOMPARE(p.color(QPalette::PlaceholderText), QColor("#808080"));
        QCOMPARE(p.color(QPalette::Disabled, QPalette::WindowText), QColor("#808080"));
        QCOMPARE(p.color(QPalette::Disabled, QPalette::Text), QColor("#808080"));
        QCOMPARE(p.color(QPalette::Disabled, QPalette::ButtonText), QColor("#808080"));

        const QString qss = buildThemeStyleSheet(t);
        QVERIFY(qss.contains("QHeaderView::section { background: #d4d0c8;"));
        QVERIFY(qss.contains("QTableWidget::item:selected { background: #0a246a; color: #ffffff; }"));
        QVERIFY(qss.contains("QMenu::item:selected { background: #0a246a; color: #ffffff; }"));
        QVERIFY(qss.contains("QToolTip { background: #ffffff; color: #000000; border: 1px solid #808080;"));
    }

    void whiteThemeContrastAndLegibility() {
        const ResolvedTheme t = resolveTheme(kWhiteToml);
        QVERIFY(t.isLight);
        QCOMPARE(t.panel, QColor("#f5f5f5"));
        QCOMPARE(t.bg, QColor("#ffffff"));
        QCOMPARE(t.button, QColor("#f5f5f5"));
        QCOMPARE(t.border, QColor("#808080"));
        QCOMPARE(t.selection, QColor("#c0c0c0"));
        QCOMPARE(t.selectionFg, QColor("#000000"));
        QCOMPARE(t.disabled, QColor("#808080"));
        QCOMPARE(t.placeholder, QColor("#808080"));
        QVERIFY(contrastRatio(t.disabled, t.panel) >= 2.5);
        QVERIFY(contrastRatio(t.placeholder, t.bg) >= 2.5);
        QVERIFY(t.placeholder != t.fg);
        QVERIFY(t.altBase != QColor("#c0c0c0") && t.altBase.lightnessF() > 0.92);
    }

    void minimalLightAndCatppuccinLatteThemes() {
        const ResolvedTheme minimal = resolveTheme("background = \"#ffffff\"\n");
        QVERIFY(minimal.isLight);
        QCOMPARE(minimal.fg, QColor("#000000"));
        QVERIFY(minimal.panel.lightnessF() > 0.85);
        QCOMPARE(minimal.button, minimal.panel);
        QVERIFY(contrastRatio(minimal.border, minimal.panel) >= 1.4);
        QVERIFY(contrastRatio(minimal.selection, minimal.bg) >= 1.35);
        QVERIFY(contrastRatio(minimal.selectionFg, minimal.selection) >= 4.5);
        QVERIFY(contrastRatio(minimal.disabled, minimal.panel) >= 2.5);
        QVERIFY(contrastRatio(minimal.placeholder, minimal.bg) >= 2.5);
        QVERIFY(minimal.placeholder != minimal.fg);

        const ResolvedTheme latte = resolveTheme(kCatppuccinLatteToml);
        QVERIFY(latte.isLight);
        QCOMPARE(latte.panel, QColor("#e3e4e8"));
        QCOMPARE(latte.bg, QColor("#eff1f5"));
        QCOMPARE(latte.button, QColor("#e3e4e8"));
        QCOMPARE(latte.selection, QColor("#ccd0da"));
        QVERIFY(contrastRatio(latte.selectionFg, latte.selection) >= 4.5);
        QVERIFY(contrastRatio(latte.disabled, latte.panel) >= 2.5);
        QVERIFY(contrastRatio(latte.placeholder, latte.bg) >= 2.5);
    }

    void darkThemesPreserved() {
        const ResolvedTheme matte = resolveTheme(kMatteBlackToml);
        QVERIFY(!matte.isLight);
        QCOMPARE(matte.panel, QColor("#0d0d0d"));
        QCOMPARE(matte.bg, QColor("#121212"));
        QCOMPARE(matte.button, QColor("#1e1e1e"));
        QCOMPARE(matte.border, QColor("#333333"));
        QCOMPARE(matte.disabled, QColor("#555555"));
        QCOMPARE(matte.placeholder, QColor("#555555"));
        QVERIFY(contrastRatio(matte.selection, matte.bg) >= 1.35);
        QVERIFY(contrastRatio(matte.selectionFg, matte.selection) >= 4.5);

        const ResolvedTheme jade = resolveTheme(kJadeHorseToml);
        QVERIFY(!jade.isLight);
        QCOMPARE(jade.panel, QColor("#0f1e19"));
        QCOMPARE(jade.bg, QColor("#142620"));
        QCOMPARE(jade.button, QColor("#203b31"));
        QCOMPARE(jade.border, QColor("#64887b"));
        QCOMPARE(jade.selection, QColor("#2b5147"));
        QVERIFY(contrastRatio(jade.selectionFg, jade.selection) >= 4.5);
    }

    void tintedIconAndLiveThemeUpdates() {
        const QPixmap darkTint = themedVigilantIcon(QColor("#000000"), 42, 2.0);
        QVERIFY(!darkTint.isNull());
        QCOMPARE(darkTint.devicePixelRatio(), 2.0);
        QCOMPARE(qRound(darkTint.width() / darkTint.devicePixelRatio()), 42);
        QCOMPARE(sampleOpaquePixel(darkTint), QColor("#000000"));
        QVERIFY(hasTransparentPixel(darkTint));

        const QPixmap jadeTint = themedVigilantIcon(QColor("#dfede5"), 42, 1.0);
        QVERIFY(!jadeTint.isNull());
        QCOMPARE(sampleOpaquePixel(jadeTint), QColor("#dfede5"));

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString darkDir = root.filePath("dark");
        const QString win2kRoot = root.filePath("win2k");
        QVERIFY(writeThemeFile(darkDir + "/colors.toml", kMatteBlackToml));
        QVERIFY(writeThemeFile(win2kRoot + "/theme/colors.toml", kWin2kToml));

        qputenv("VIGILANT_THEME_DIR", darkDir.toUtf8());
        applyTheme(*qApp);
        QCOMPARE(qApp->palette().color(QPalette::Window), QColor("#0d0d0d"));

        MainWindow window;
        auto *titleIcon = window.findChild<QLabel *>("vigilantTitleIcon");
        QVERIFY(titleIcon != nullptr);
        QCOMPARE(sampleOpaquePixel(titleIcon->pixmap()), QColor("#bebebe"));
        QCOMPARE(sampleOpaquePixel(window.windowIcon().pixmap(64, 64)), QColor("#bebebe"));

        // Switch theme live via VIGILANT_THEME_DIR (including nested theme/colors.toml)
        qputenv("VIGILANT_THEME_DIR", win2kRoot.toUtf8());
        applyTheme(*qApp);
        QCoreApplication::processEvents();
        QCOMPARE(qApp->palette().color(QPalette::Window), QColor("#d4d0c8"));
        QCOMPARE(sampleOpaquePixel(titleIcon->pixmap()), QColor("#000000"));
        QCOMPARE(sampleOpaquePixel(qApp->windowIcon().pixmap(64, 64)), QColor("#000000"));
        QCOMPARE(sampleOpaquePixel(window.windowIcon().pixmap(64, 64)), QColor("#000000"));

        // Verify About dialog creates tinted vigilantAboutIcon
        QPushButton *aboutButton = nullptr;
        for (QPushButton *btn : window.findChildren<QPushButton *>()) {
            if (btn->text() == "About") { aboutButton = btn; break; }
        }
        QVERIFY(aboutButton != nullptr);
        bool sawAboutIcon = false;
        QColor aboutIconColor;
        QTimer::singleShot(0, &window, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                if (auto *aboutIcon = dialog->findChild<QLabel *>("vigilantAboutIcon")) {
                    sawAboutIcon = true;
                    aboutIconColor = sampleOpaquePixel(aboutIcon->pixmap());
                }
                dialog->accept();
            }
        });
        aboutButton->click();
        QVERIFY(sawAboutIcon);
        QCOMPARE(aboutIconColor, QColor("#000000"));

        qunsetenv("VIGILANT_THEME_DIR");
    }
};

QTEST_MAIN(ThemeTest)
#include "theme_test.moc"
