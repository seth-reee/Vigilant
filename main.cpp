#include "platform.h"
#include <QDesktopServices>
#include <QUrl>
#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPalette>
#include <QProcess>
#include <QPushButton>
#include <QPixmap>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

enum class Kind { Desktop, UserUnit, SystemUnit };

struct Entry {
    Kind kind;
    QString name;
    QString source;
    QString detail;
    QString key;
    QString path;
    QString globalPath;
    QString state;
    bool enabled = false;
    bool deletable = false;
    bool managed = false;
};

QString configHome() {
    const QString value = qEnvironmentVariable("XDG_CONFIG_HOME");
    return value.isEmpty() ? QDir::homePath() + "/.config" : value;
}

QString autostartDir() { return configHome() + "/autostart"; }
QString userUnitDir() { return configHome() + "/systemd/user"; }

bool safeDesktopName(const QString &name) {
    static const QRegularExpression pattern(R"(^[A-Za-z0-9][A-Za-z0-9_.@+-]*\.desktop$)");
    return pattern.match(name).hasMatch();
}

bool safeUnitName(const QString &name) {
    static const QRegularExpression pattern(R"(^[A-Za-z0-9][A-Za-z0-9_.@-]*\.(service|timer)$)");
    return pattern.match(name).hasMatch();
}

QHash<QString, QString> desktopValues(const QByteArray &bytes) {
    static const QSet<QString> wanted{"Name", "Exec", "Hidden", "X-GNOME-Autostart-enabled"};
    QHash<QString, QString> values;
    bool inGroup = false;
    for (const QByteArray &raw : bytes.split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.startsWith('[')) {
            inGroup = line == "[Desktop Entry]";
            continue;
        }
        if (!inGroup) continue;
        const int equals = line.indexOf('=');
        if (equals > 0) {
            const QString key = line.left(equals);
            if (wanted.contains(key) && !values.contains(key))
                values.insert(key, line.mid(equals + 1).trimmed());
        }
    }
    return values;
}

bool writeFile(const QString &path, const QByteArray &data, QString *error) {
    if (nixManagedPath(path)) { *error = managedEntryMessage(); return false; }
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        *error = "Could not create the destination directory.";
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        *error = "Could not write " + path + ": " + file.errorString();
        return false;
    }
    return true;
}

bool removeStartupFile(const QString &path, QString *error) {
    if (nixManagedPath(path)) { *error = managedEntryMessage(); return false; }
    if (QFile::remove(path)) return true;
    *error = "Could not remove " + path;
    return false;
}

bool managedEntry(const Entry &entry, HostSystem system = hostSystem()) {
    return entry.managed || nixManagedPath(entry.path) ||
           (system == HostSystem::NixOS && entry.kind == Kind::SystemUnit);
}

bool readFile(const QString &path, QByteArray *data, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = "Could not read " + path + ": " + file.errorString();
        return false;
    }
    *data = file.readAll();
    return true;
}

bool restoreStartupFile(const QList<Entry> &entries, Kind kind, const QString &name,
                        const QByteArray &data, QString *error) {
    for (const auto &entry : entries) {
        if (entry.kind == kind && entry.key == name && managedEntry(entry)) {
            *error = name + ": " + managedEntryMessage();
            return false;
        }
    }
    const QString path = (kind == Kind::Desktop ? autostartDir() : userUnitDir()) + '/' + name;
    return writeFile(path, data, error);
}

bool setDesktopHidden(const Entry &entry, bool hidden, QString *error) {
    if (managedEntry(entry)) { *error = managedEntryMessage(); return false; }
    const QString target = autostartDir() + '/' + entry.key;
    QByteArray bytes;
    if (QFileInfo::exists(target)) {
        if (!readFile(target, &bytes, error)) return false;
    } else {
        if (entry.globalPath.isEmpty()) {
            *error = "The desktop entry no longer exists.";
            return false;
        }
        if (!readFile(entry.globalPath, &bytes, error)) return false;
    }

    QList<QByteArray> lines = bytes.split('\n');
    bool inGroup = false;
    bool found = false;
    for (QByteArray &line : lines) {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.startsWith('[')) inGroup = trimmed == "[Desktop Entry]";
        if (inGroup && trimmed.startsWith("Hidden=")) {
            line = hidden ? "Hidden=true" : "Hidden=false";
            found = true;
        }
        if (inGroup && trimmed.startsWith("X-GNOME-Autostart-enabled="))
            line = hidden ? "X-GNOME-Autostart-enabled=false" : "X-GNOME-Autostart-enabled=true";
    }
    if (!found) {
        int groupLine = -1;
        for (int i = 0; i < lines.size(); ++i)
            if (lines[i].trimmed() == "[Desktop Entry]") { groupLine = i; break; }
        if (groupLine < 0) {
            *error = "This file has no [Desktop Entry] section.";
            return false;
        }
        lines.insert(groupLine + 1, hidden ? "Hidden=true" : "Hidden=false");
    }
    return writeFile(target, lines.join('\n'), error);
}

bool runProcess(const QString &program, const QStringList &args, QString *error) {
    if (program.isEmpty()) { *error = "The required system command is not installed."; return false; }
    QProcess process;
    process.start(program, args);
    if (!process.waitForStarted(5000)) {
        *error = "Could not start " + program + ": " + process.errorString();
        return false;
    }
    if (!process.waitForFinished(120000)) {
        process.kill();
        *error = "The command timed out.";
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        *error = QString::fromUtf8(process.readAllStandardError()).trimmed();
        if (error->isEmpty()) *error = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
        if (error->isEmpty()) *error = program + " failed.";
        return false;
    }
    return true;
}

bool setUnitEnabled(const Entry &entry, bool enabled, QString *error) {
    if (managedEntry(entry)) { *error = managedEntryMessage(); return false; }
    if (!safeUnitName(entry.key)) { *error = "Invalid unit name."; return false; }
    const QString command = enabled ? "enable" : "disable";
    if (entry.kind == Kind::UserUnit)
        return runProcess(hostExecutable("systemctl"), {"--user", command, "--", entry.key}, error);
    const QString systemctl = hostExecutable("systemctl");
    const QString resolved = QFileInfo(systemctl).canonicalFilePath();
    if (!resolved.startsWith("/usr/bin/") && !inNixStore(resolved)) {
        *error = "Cannot find a system-installed systemctl for administrator actions.";
        return false;
    }
    return runProcess(hostExecutable("pkexec"), {systemctl, command, "--", entry.key}, error);
}

QMap<QString, QString> desktopFiles(const QString &directory) {
    QMap<QString, QString> result;
    QDir dir(directory);
    for (const QString &name : dir.entryList({"*.desktop"}, QDir::Files | QDir::NoDotAndDotDot)) {
        if (safeDesktopName(name)) result.insert(name, dir.filePath(name));
    }
    return result;
}

QList<Entry> scanDesktop() {
    QMap<QString, QString> global;
    QStringList dirs = qEnvironmentVariable("XDG_CONFIG_DIRS", "/etc/xdg").split(':', Qt::SkipEmptyParts);
    for (const QString &dir : dirs) {
        const auto found = desktopFiles(dir + "/autostart");
        for (auto it = found.begin(); it != found.end(); ++it)
            if (!global.contains(it.key())) global.insert(it.key(), it.value());
    }
    const auto user = desktopFiles(autostartDir());
    QSet<QString> names;
    for (auto it = global.begin(); it != global.end(); ++it) names.insert(it.key());
    for (auto it = user.begin(); it != user.end(); ++it) names.insert(it.key());

    QList<Entry> entries;
    for (const QString &name : names) {
        const QString path = user.value(name, global.value(name));
        QByteArray bytes;
        QString error;
        if (!readFile(path, &bytes, &error)) continue;
        Entry entry;
        entry.kind = Kind::Desktop;
        entry.key = name;
        entry.path = path;
        entry.globalPath = global.value(name);
        const auto values = desktopValues(bytes);
        entry.name = values.value("Name");
        if (entry.name.isEmpty()) entry.name = name;
        entry.detail = values.value("Exec");
        entry.enabled = values.value("Hidden").compare("true", Qt::CaseInsensitive) != 0 &&
                        values.value("X-GNOME-Autostart-enabled").compare("false", Qt::CaseInsensitive) != 0;
        entry.state = entry.enabled ? "Enabled" : "Disabled";
        entry.source = user.contains(name) ? (global.contains(name) ? "User override" : "User app") : "System app";
        entry.managed = nixManagedPath(entry.path);
        entry.deletable = user.contains(name) && !entry.managed;
        if (entry.managed) entry.source += " (Nix managed)";
        entries.append(entry);
    }
    return entries;
}

QList<Entry> scanUnits(bool user) {
    QList<Entry> entries;
    QProcess process;
    QStringList args;
    if (user) args << "--user";
    args << "list-unit-files" << "--type=service,timer" << "--no-legend" << "--no-pager";
    process.start(hostExecutable("systemctl"), args);
    if (!process.waitForFinished(10000) || process.exitCode() != 0) return entries;
    static const QRegularExpression whitespace("\\s+");
    const QString output = QString::fromUtf8(process.readAllStandardOutput());
    for (const QString &line : output.split('\n', Qt::SkipEmptyParts)) {
        const QStringList columns = line.trimmed().split(whitespace, Qt::SkipEmptyParts);
        if (columns.size() < 2 || !safeUnitName(columns[0])) continue;
        const QString state = columns[1];
        Entry entry;
        entry.kind = user ? Kind::UserUnit : Kind::SystemUnit;
        entry.key = columns[0];
        entry.name = entry.key;
        entry.source = user ? "User systemd" : "System systemd";
        entry.detail = entry.key.endsWith(".timer") ? "Timer" : "Service";
        entry.state = state;
        entry.enabled = state.startsWith("enabled");
        const QString localPath = userUnitDir() + '/' + entry.key;
        const QFileInfo info(localPath);
        if (user && info.exists()) entry.path = localPath;
        entry.deletable = user && info.isFile() && !info.isSymLink();
        entries.append(entry);
    }
    QStringList inspect;
    if (user) inspect << "--user";
    inspect << "show" << "--property=Id,FragmentPath" << "--no-pager" << "--";
    for (const auto &entry : entries) inspect << entry.key;
    if (!entries.isEmpty()) {
        QProcess details;
        details.start(hostExecutable("systemctl"), inspect);
        if (details.waitForFinished(10000) && details.exitCode() == 0) {
            QHash<QString, QString> paths;
            QString id, fragment;
            const auto record = [&] { if (!id.isEmpty()) paths.insert(id, fragment); };
            for (const auto &line : QString::fromUtf8(details.readAllStandardOutput()).split('\n')) {
                if (line.isEmpty()) { record(); id.clear(); fragment.clear(); }
                else if (line.startsWith("Id=")) id = line.mid(3);
                else if (line.startsWith("FragmentPath=")) fragment = line.mid(13);
            }
            record();
            for (auto &entry : entries) {
                if (entry.path.isEmpty()) entry.path = paths.value(entry.key);
                entry.managed = managedEntry(entry) || nixManagedPath(paths.value(entry.key)) ||
                    (user && nixManagedPath("/etc/systemd/user/" + entry.key));
                entry.deletable = entry.deletable && !entry.managed;
                if (entry.managed) entry.source += " (Nix managed)";
            }
        }
    }
    // NixOS system units are declarative even if querying their source failed.
    for (auto &entry : entries) {
        entry.managed = managedEntry(entry) ||
            (hostSystem() == HostSystem::NixOS && user && entry.path.isEmpty());
        entry.deletable = entry.deletable && !entry.managed;
        if (entry.managed && !entry.source.endsWith(" (Nix managed)")) entry.source += " (Nix managed)";
    }
    // Keep declarative static/masked units visible for inspection and restore protection.
    entries.erase(std::remove_if(entries.begin(), entries.end(), [](const Entry &entry) {
        return !entry.managed && entry.state != "enabled" && entry.state != "enabled-runtime" &&
               entry.state != "disabled";
    }), entries.end());
    return entries;
}

QString sourcePath(const Entry &entry, QString *error) {
    if (entry.kind == Kind::Desktop || !entry.path.isEmpty()) return entry.path;
    QStringList args;
    if (entry.kind == Kind::UserUnit) args << "--user";
    args << "show" << "--property=FragmentPath" << "--value" << entry.key;
    QProcess process;
    process.start(hostExecutable("systemctl"), args);
    if (!process.waitForFinished(10000) || process.exitCode() != 0) {
        *error = QString::fromUtf8(process.readAllStandardError()).trimmed();
        if (error->isEmpty()) *error = "Could not locate the unit file.";
        return {};
    }
    const QString path = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    if (path.isEmpty()) *error = "This unit has no installed service file.";
    return path;
}

QString themeFilePath() {
    const QString overrideDir = qEnvironmentVariable("VIGILANT_THEME_DIR");
    if (!overrideDir.isEmpty()) {
        const QString direct = overrideDir + "/colors.toml";
        if (QFileInfo::exists(direct)) return direct;
        const QString nested = overrideDir + "/theme/colors.toml";
        if (QFileInfo::exists(nested)) return nested;
        return direct;
    }
    return qEnvironmentVariable("XDG_STATE_HOME", QDir::homePath() + "/.local/state") +
           "/omarchy/current/theme/colors.toml";
}

QByteArray themeData(QString *resolvedPath = nullptr) {
    const QString path = themeFilePath();
    if (resolvedPath) *resolvedPath = path;
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QMap<QString, QColor> themeColors(const QByteArray &data) {
    QMap<QString, QColor> colors;
    static const QRegularExpression line(
        R"re(^\s*([A-Za-z0-9_]+)\s*=\s*(?:"(#[0-9A-Fa-f]{6})"|'(#[0-9A-Fa-f]{6})'|(#[0-9A-Fa-f]{6}))\s*(?:#.*)?$)re");
    for (const QString &raw : QString::fromUtf8(data).split('\n')) {
        const QString text = raw.trimmed();
        if (text.isEmpty() || text.startsWith('#')) continue;
        const auto match = line.match(text);
        if (!match.hasMatch()) continue;
        QString hex = match.captured(2);
        if (hex.isEmpty()) hex = match.captured(3);
        if (hex.isEmpty()) hex = match.captured(4);
        const QColor color(hex);
        if (color.isValid()) colors.insert(match.captured(1), color);
    }
    return colors;
}

double linearizeChannel(double c) {
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double relativeLuminance(const QColor &color) {
    return 0.2126 * linearizeChannel(color.redF()) +
           0.7152 * linearizeChannel(color.greenF()) +
           0.0722 * linearizeChannel(color.blueF());
}

double contrastRatio(const QColor &a, const QColor &b) {
    const double la = relativeLuminance(a);
    const double lb = relativeLuminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

QColor blendColors(const QColor &a, const QColor &b, double ratio) {
    const double t = std::clamp(ratio, 0.0, 1.0);
    return QColor::fromRgbF(
        a.redF() * (1.0 - t) + b.redF() * t,
        a.greenF() * (1.0 - t) + b.greenF() * t,
        a.blueF() * (1.0 - t) + b.blueF() * t);
}

QColor pickMutedText(const QMap<QString, QColor> &colors, const QColor &surface, const QColor &fg) {
    constexpr double kMinContrast = 2.5;
    for (const char *key : {"dark_foreground", "muted"}) {
        const auto it = colors.constFind(QLatin1String(key));
        if (it != colors.constEnd() &&
            contrastRatio(*it, surface) >= kMinContrast &&
            contrastRatio(*it, fg) >= 1.2) {
            return *it;
        }
    }
    for (int pct = 50; pct <= 75; pct += 5) {
        const QColor candidate = blendColors(surface, fg, pct / 100.0);
        if (contrastRatio(candidate, surface) >= kMinContrast) return candidate;
    }
    return blendColors(surface, fg, 0.65);
}

struct ResolvedTheme {
    bool isLight = false;
    QColor bg;
    QColor panel;
    QColor surface;
    QColor altBase;
    QColor button;
    QColor fg;
    QColor accent;
    QColor border;
    QColor selection;
    QColor selectionFg;
    QColor disabled;
    QColor placeholder;
};

ResolvedTheme resolveTheme(const QByteArray &data) {
    const auto colors = themeColors(data);
    ResolvedTheme t;
    t.bg = colors.value("background", QColor("#121212"));
    t.isLight = t.bg.lightnessF() >= 0.5;
    t.fg = colors.contains("foreground")
               ? colors.value("foreground")
               : (t.isLight ? QColor("#000000") : QColor("#bebebe"));
    t.accent = colors.contains("accent")
                   ? colors.value("accent")
                   : (t.isLight ? QColor("#0a246a") : QColor("#e68e0d"));
    t.panel = colors.contains("dark_background")
                  ? colors.value("dark_background")
                  : (t.isLight ? blendColors(t.bg, t.fg, 0.06) : t.bg.darker(130));
    t.surface = colors.contains("lighter_background")
                    ? colors.value("lighter_background")
                    : blendColors(t.bg, t.fg, 0.08);
    t.altBase = blendColors(t.bg, t.fg, 0.04);
    t.button = t.isLight ? t.panel : t.surface;

    if (colors.contains("muted") && contrastRatio(colors.value("muted"), t.panel) >= 1.4) {
        t.border = colors.value("muted");
    } else if (colors.contains("lighter_background") && contrastRatio(t.surface, t.panel) >= 1.4) {
        t.border = t.surface;
    } else {
        t.border = blendColors(t.panel, t.fg, 0.30);
        if (contrastRatio(t.border, t.panel) < 1.4)
            t.border = blendColors(t.panel, t.fg, 0.45);
    }

    if (colors.contains("selection_background")) t.selection = colors.value("selection_background");
    else if (colors.contains("selection")) t.selection = colors.value("selection");
    else t.selection = t.accent;
    if (contrastRatio(t.selection, t.bg) < 1.35) {
        for (int step = 1; step <= 10; ++step) {
            const QColor candidate = blendColors(t.selection, t.fg, step * 0.05);
            if (contrastRatio(candidate, t.bg) >= 1.35) {
                t.selection = candidate;
                break;
            }
        }
        if (contrastRatio(t.selection, t.bg) < 1.35)
            t.selection = blendColors(t.bg, t.fg, 0.30);
    }

    if (colors.contains("selection_foreground") &&
        contrastRatio(colors.value("selection_foreground"), t.selection) >= 4.5) {
        t.selectionFg = colors.value("selection_foreground");
    } else {
        const QColor candidates[] = {t.fg, t.bg, QColor("#ffffff"), QColor("#000000")};
        t.selectionFg = candidates[0];
        double best = contrastRatio(candidates[0], t.selection);
        for (int i = 1; i < 4; ++i) {
            const double ratio = contrastRatio(candidates[i], t.selection);
            if (ratio > best) {
                best = ratio;
                t.selectionFg = candidates[i];
            }
        }
    }

    t.disabled = pickMutedText(colors, t.panel, t.fg);
    t.placeholder = pickMutedText(colors, t.bg, t.fg);
    return t;
}

QPalette buildThemePalette(const ResolvedTheme &t) {
    QPalette palette(t.button, t.panel);
    const QColor light = t.isLight ? t.bg : t.surface.lighter(130);
    palette.setColor(QPalette::Window, t.panel);
    palette.setColor(QPalette::WindowText, t.fg);
    palette.setColor(QPalette::Base, t.bg);
    palette.setColor(QPalette::AlternateBase, t.altBase);
    palette.setColor(QPalette::ToolTipBase, t.bg);
    palette.setColor(QPalette::ToolTipText, t.fg);
    palette.setColor(QPalette::PlaceholderText, t.placeholder);
    palette.setColor(QPalette::Text, t.fg);
    palette.setColor(QPalette::Button, t.button);
    palette.setColor(QPalette::ButtonText, t.fg);
    palette.setColor(QPalette::BrightText, t.selectionFg);
    palette.setColor(QPalette::Highlight, t.selection);
    palette.setColor(QPalette::HighlightedText, t.selectionFg);
    palette.setColor(QPalette::Link, t.accent);
    palette.setColor(QPalette::LinkVisited, t.accent);
    palette.setColor(QPalette::Light, light);
    palette.setColor(QPalette::Midlight, blendColors(t.button, light, 0.5));
    palette.setColor(QPalette::Mid, t.border);
    palette.setColor(QPalette::Dark, t.isLight ? t.border : t.panel.darker(140));
    palette.setColor(QPalette::Shadow, t.isLight ? t.fg : QColor("#000000"));
    palette.setColor(QPalette::Disabled, QPalette::WindowText, t.disabled);
    palette.setColor(QPalette::Disabled, QPalette::Text, t.disabled);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, t.disabled);
    return palette;
}

QString buildThemeStyleSheet(const ResolvedTheme &t) {
    return QString(
               "QWidget { font-size: 13px; } "
               "QPushButton, QLineEdit, QComboBox { padding: 7px 10px; border: 1px solid %1; border-radius: 6px; } "
               "QPushButton { background: %4; } "
               "QLineEdit, QComboBox { background: %8; } "
               "QPushButton:hover { border-color: %2; } "
               "QPushButton:disabled { color: %3; } "
               "QTableWidget { border: 1px solid %1; border-radius: 6px; gridline-color: %1; } "
               "QHeaderView::section { background: %4; color: %7; padding: 8px; border: none; border-bottom: 1px solid %1; } "
               "QTableWidget::item { padding: 5px; } "
               "QTableWidget::item:selected { background: %5; color: %6; } "
               "QMenu::item:selected { background: %5; color: %6; } "
               "QToolTip { background: %8; color: %7; border: 1px solid %1; padding: 4px 6px; }")
        .arg(t.border.name(), t.accent.name(), t.disabled.name(), t.button.name(),
             t.selection.name(), t.selectionFg.name(), t.fg.name(), t.bg.name());
}

QPixmap themedVigilantIcon(const QColor &fg, int size, qreal dpr = 1.0) {
    const qreal scale = std::max<qreal>(1.0, dpr);
    const int px = std::max(1, qRound(size * scale));
    QImage source(":/vigilant.png");
    if (source.isNull()) return {};
    source = source.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                   .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage tinted(source.size(), QImage::Format_ARGB32_Premultiplied);
    tinted.fill(Qt::transparent);
    QPainter painter(&tinted);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(0, 0, source);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(tinted.rect(), fg);
    painter.end();
    tinted.setDevicePixelRatio(scale);
    return QPixmap::fromImage(tinted);
}

QIcon themedVigilantAppIcon(const QColor &fg) {
    QIcon icon;
    for (int s : {32, 64, 128}) {
        const QPixmap pm = themedVigilantIcon(fg, s, 1.0);
        if (!pm.isNull()) icon.addPixmap(pm);
    }
    return icon.isNull() ? QIcon(":/vigilant.png") : icon;
}

void applyTheme(QApplication &app) {
    static QString lastPath;
    static QByteArray lastData;
    static bool applied = false;
    QString path;
    const QByteArray data = themeData(&path);
    if (applied && path == lastPath && data == lastData) return;
    lastPath = path;
    lastData = data;
    applied = true;
    const ResolvedTheme theme = resolveTheme(data);
    app.setPalette(buildThemePalette(theme));
    app.setStyleSheet(buildThemeStyleSheet(theme));
    const QIcon appIcon = themedVigilantAppIcon(theme.fg);
    app.setWindowIcon(appIcon);
    for (QWidget *widget : app.topLevelWidgets()) {
        if (widget && widget->isWindow()) widget->setWindowIcon(appIcon);
    }
}

class ThemedIconLabel : public QLabel {
public:
    explicit ThemedIconLabel(int size, const QString &name = {}) : size_(size) {
        if (!name.isEmpty()) setObjectName(name);
        updateIcon();
    }

protected:
    void changeEvent(QEvent *event) override {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::PaletteChange ||
            event->type() == QEvent::ApplicationPaletteChange ||
            event->type() == QEvent::DevicePixelRatioChange) {
            updateIcon();
        }
    }

private:
    void updateIcon() {
        setPixmap(themedVigilantIcon(palette().color(QPalette::WindowText), size_, devicePixelRatioF()));
    }

    int size_;
};

class ThemeLinkLabel : public QLabel {
public:
    ThemeLinkLabel() {
        setOpenExternalLinks(true);
        updateLink();
    }

protected:
    void changeEvent(QEvent *event) override {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::PaletteChange ||
            event->type() == QEvent::ApplicationPaletteChange)
            updateLink();
    }

private:
    void updateLink() {
        setText(QString("Created by seth-reee · <a href=\"https://github.com/seth-reee\" "
                        "style=\"color: %1;\">GitHub profile</a>")
                    .arg(palette().color(QPalette::Link).name()));
    }
};

class MainWindow : public QMainWindow {
public:
    MainWindow() {
        setWindowTitle("Vigilant");
        setWindowIcon(qApp->windowIcon());
        resize(1040, 650);
        auto *central = new QWidget;
        auto *layout = new QVBoxLayout(central);
        layout->setContentsMargins(20, 20, 20, 12);
        layout->setSpacing(12);

        auto *title = new QLabel("Vigilant");
        QFont titleFont = title->font();
        titleFont.setPointSize(18);
        titleFont.setBold(true);
        title->setFont(titleFont);
        auto *titleRow = new QHBoxLayout;
        auto *about = new QPushButton("About");
        auto *titleIcon = new ThemedIconLabel(42, "vigilantTitleIcon");
        titleRow->addWidget(titleIcon);
        titleRow->addWidget(title);
        titleRow->addStretch();
        titleRow->addWidget(about);
        layout->addLayout(titleRow);
        auto *subtitle = new QLabel("Manage apps and services that start with your session or system.");
        layout->addWidget(subtitle);

        auto *filterRow = new QHBoxLayout;
        search_ = new QLineEdit;
        search_->setPlaceholderText("Search entries…");
        source_ = new QComboBox;
        source_->addItems({"All sources", "Desktop apps", "User systemd", "System systemd"});
        filterRow->addWidget(search_, 1);
        filterRow->addWidget(source_);
        layout->addLayout(filterRow);

        table_ = new QTableWidget;
        table_->setColumnCount(4);
        table_->setHorizontalHeaderLabels({"Name", "Source", "State", "Command / type"});
        table_->setSelectionBehavior(QAbstractItemView::SelectRows);
        table_->setSelectionMode(QAbstractItemView::SingleSelection);
        table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table_->setAlternatingRowColors(true);
        table_->setContextMenuPolicy(Qt::CustomContextMenu);
        table_->verticalHeader()->hide();
        table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
        layout->addWidget(table_, 1);

        auto *actions = new QHBoxLayout;
        refresh_ = new QPushButton("Refresh");
        backup_ = new QPushButton("Save backup…");
        restore_ = new QPushButton("Load backup…");
        enable_ = new QPushButton("Enable");
        disable_ = new QPushButton("Disable");
        remove_ = new QPushButton("Delete…");
        actions->addWidget(refresh_);
        actions->addWidget(backup_);
        actions->addWidget(restore_);
        actions->addStretch();
        actions->addWidget(enable_);
        actions->addWidget(disable_);
        actions->addWidget(remove_);
        layout->addLayout(actions);
        setCentralWidget(central);
        statusBar()->showMessage("Ready");

        connect(refresh_, &QPushButton::clicked, this, [this] { refresh(); });
        connect(backup_, &QPushButton::clicked, this, [this] { saveBackup(); });
        connect(restore_, &QPushButton::clicked, this, [this] { loadBackup(); });
        connect(enable_, &QPushButton::clicked, this, [this] { changeState(true); });
        connect(disable_, &QPushButton::clicked, this, [this] { changeState(false); });
        connect(remove_, &QPushButton::clicked, this, [this] { deleteEntry(); });
        connect(about, &QPushButton::clicked, this, [this] { showAbout(); });
        connect(search_, &QLineEdit::textChanged, this, [this] { populate(); });
        connect(source_, &QComboBox::currentIndexChanged, this, [this] { populate(); });
        connect(table_, &QTableWidget::itemSelectionChanged, this, [this] { updateButtons(); });
        connect(table_, &QTableWidget::customContextMenuRequested, this, [this](const QPoint &position) {
            QTableWidgetItem *item = table_->itemAt(position);
            if (!item) return;
            table_->selectRow(item->row());
            QMenu menu(this);
            QAction *open = menu.addAction("Open in default editor");
            if (menu.exec(table_->viewport()->mapToGlobal(position)) == open) openSourceFile();
        });
        refresh();
        auto *themeTimer = new QTimer(this);
        connect(themeTimer, &QTimer::timeout, this, [] { applyTheme(*qApp); });
        themeTimer->start(5000);
    }

private:
    void showAbout() {
        QDialog dialog(this);
        dialog.setWindowTitle("About Vigilant");
        dialog.resize(580, 440);
        auto *layout = new QVBoxLayout(&dialog);
        layout->setContentsMargins(20, 20, 20, 20);
        layout->setSpacing(10);

        auto *aboutIcon = new ThemedIconLabel(72, "vigilantAboutIcon");
        layout->addWidget(aboutIcon);
        auto *heading = new QLabel("Vigilant " + qApp->applicationVersion());
        QFont font = heading->font();
        font.setPointSize(17);
        font.setBold(true);
        heading->setFont(font);
        layout->addWidget(heading);
        layout->addWidget(new QLabel("A startup entry manager for Omarchy."));

        layout->addWidget(new ThemeLinkLabel);
        layout->addWidget(new QLabel("MIT License · Copyright © 2026 seth-reee"));

        QFile license(":/LICENSE");
        auto *licenseText = new QTextBrowser;
        if (license.open(QIODevice::ReadOnly)) licenseText->setPlainText(QString::fromUtf8(license.readAll()));
        layout->addWidget(licenseText, 1);

        auto *close = new QPushButton("Close");
        auto *bottom = new QHBoxLayout;
        bottom->addStretch();
        bottom->addWidget(close);
        layout->addLayout(bottom);
        connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
        dialog.exec();
    }

    void refresh() {
        entries_ = scanDesktop();
        entries_.append(scanUnits(true));
        entries_.append(scanUnits(false));
        std::sort(entries_.begin(), entries_.end(), [](const Entry &a, const Entry &b) {
            return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
        });
        populate();
        statusBar()->showMessage(hostExecutable("systemctl").isEmpty()
            ? "systemctl is unavailable; showing desktop startup entries only."
            : QString::number(entries_.size()) + " entries found", 5000);
    }

    void populate() {
        const QString query = search_->text().trimmed();
        const int source = source_->currentIndex();
        QVector<int> visible;
        visible.reserve(entries_.size());
        for (int i = 0; i < entries_.size(); ++i) {
            const Entry &e = entries_[i];
            if ((source == 1 && e.kind != Kind::Desktop) ||
                (source == 2 && e.kind != Kind::UserUnit) ||
                (source == 3 && e.kind != Kind::SystemUnit)) continue;
            if (!query.isEmpty() && !e.name.contains(query, Qt::CaseInsensitive) &&
                !e.key.contains(query, Qt::CaseInsensitive) &&
                !e.detail.contains(query, Qt::CaseInsensitive)) continue;
            visible.append(i);
        }
        table_->setUpdatesEnabled(false);
        QSignalBlocker blocker(table_);
        table_->clearSelection();
        table_->setCurrentCell(-1, -1);
        table_->clearContents();
        table_->setRowCount(visible.size());
        for (int row = 0; row < visible.size(); ++row) {
            const int i = visible[row];
            const Entry &e = entries_[i];
            const QStringList cells = {e.name, e.source, e.state, e.detail};
            for (int col = 0; col < cells.size(); ++col) {
                auto *item = new QTableWidgetItem(cells[col]);
                item->setData(Qt::UserRole, i);
                item->setToolTip(e.managed ? managedEntryMessage() + "\n" + e.path : e.path);
                table_->setItem(row, col, item);
            }
        }
        table_->setUpdatesEnabled(true);
        updateButtons();
    }

    const Entry *selected() const {
        const int row = table_->currentRow();
        if (row < 0 || !table_->item(row, 0)) return nullptr;
        const int index = table_->item(row, 0)->data(Qt::UserRole).toInt();
        return index >= 0 && index < entries_.size() ? &entries_[index] : nullptr;
    }

    void updateButtons() {
        const Entry *entry = selected();
        const bool editable = entry && !managedEntry(*entry);
        enable_->setEnabled(editable && !entry->enabled);
        disable_->setEnabled(editable && entry->enabled);
        remove_->setEnabled(editable && entry->deletable);
        const QString explanation = entry && !editable ? managedEntryMessage() : QString();
        enable_->setToolTip(explanation);
        disable_->setToolTip(explanation);
        remove_->setToolTip(explanation);
    }

    void openSourceFile() {
        const Entry *entry = selected();
        if (!entry) return;
        QString error;
        const QString path = sourcePath(*entry, &error);
        if (path.isEmpty() || !QFileInfo(path).isFile()) {
            QMessageBox::warning(this, "Cannot open file",
                                 error.isEmpty() ? "The source file is no longer available." : error);
            return;
        }
        const QString omarchy = QStandardPaths::findExecutable("omarchy");
        if (!omarchy.isEmpty() && QProcess::startDetached(omarchy, {"launch", "editor", path})) return;
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            QMessageBox::warning(this, "Cannot open file", "Could not launch the default editor.");
    }

    void changeState(bool enabled) {
        const Entry *entry = selected();
        if (!entry) return;
        QString error;
        const bool ok = entry->kind == Kind::Desktop ? setDesktopHidden(*entry, !enabled, &error)
                                                      : setUnitEnabled(*entry, enabled, &error);
        if (!ok) QMessageBox::warning(this, "Action failed", error);
        refresh();
    }

    void deleteEntry() {
        const Entry *entry = selected();
        if (!entry || managedEntry(*entry) || !entry->deletable) return;
        const Entry copy = *entry;
        const QString explanation = copy.kind == Kind::Desktop && !copy.globalPath.isEmpty()
            ? "This deletes the user override. The system desktop entry will become visible again."
            : "This deletes the local startup file.";
        if (QMessageBox::question(this, "Delete startup entry",
                                  "Delete " + copy.name + "?\n\n" + explanation) != QMessageBox::Yes) return;
        QString error;
        if (copy.kind == Kind::UserUnit && copy.enabled && !setUnitEnabled(copy, false, &error)) {
            QMessageBox::warning(this, "Action failed", error);
            return;
        }
        if (!removeStartupFile(copy.path, &error)) {
            QMessageBox::warning(this, "Action failed", error);
            return;
        }
        if (copy.kind == Kind::UserUnit && !runProcess(hostExecutable("systemctl"), {"--user", "daemon-reload"}, &error))
            QMessageBox::warning(this, "Reload failed", error);
        refresh();
    }

    void saveBackup() {
        const QString suggested = QDir::homePath() + "/vigilant-" +
            QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss") + ".json";
        const QString path = QFileDialog::getSaveFileName(this, "Save startup backup", suggested, "JSON (*.json)");
        if (path.isEmpty()) return;
        QJsonObject root;
        root["format"] = "vigilant-1";
        root["created"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        QJsonArray files;
        const auto userFiles = desktopFiles(autostartDir());
        for (auto it = userFiles.begin(); it != userFiles.end(); ++it) {
            if (nixManagedPath(it.value())) continue;
            QByteArray bytes;
            QString error;
            if (!readFile(it.value(), &bytes, &error)) {
                QMessageBox::warning(this, "Backup failed", error);
                return;
            }
            files.append(QJsonObject{{"name", it.key()}, {"data", QString::fromLatin1(bytes.toBase64())}});
        }
        root["userDesktopFiles"] = files;
        QJsonArray userUnits;
        QDir unitDirectory(userUnitDir());
        for (const QString &name : unitDirectory.entryList({"*.service", "*.timer"}, QDir::Files | QDir::NoDotAndDotDot)) {
            if (!safeUnitName(name)) continue;
            const QFileInfo info(unitDirectory.filePath(name));
            if (info.isSymLink() || nixManagedPath(info.filePath())) continue;
            QByteArray bytes;
            QString error;
            if (!readFile(info.filePath(), &bytes, &error)) {
                QMessageBox::warning(this, "Backup failed", error);
                return;
            }
            userUnits.append(QJsonObject{{"name", name}, {"data", QString::fromLatin1(bytes.toBase64())}});
        }
        root["userUnitFiles"] = userUnits;
        QJsonArray globalNames;
        QJsonArray units;
        for (const Entry &entry : entries_) {
            if (!managedEntry(entry) && entry.kind == Kind::Desktop && !entry.globalPath.isEmpty()) globalNames.append(entry.key);
            if (!managedEntry(entry) && entry.kind != Kind::Desktop)
                units.append(QJsonObject{{"scope", entry.kind == Kind::UserUnit ? "user" : "system"},
                                         {"name", entry.key}, {"enabled", entry.enabled}});
        }
        root["globalDesktopNames"] = globalNames;
        root["units"] = units;
        QString error;
        if (!writeFile(path, QJsonDocument(root).toJson(QJsonDocument::Indented), &error))
            QMessageBox::warning(this, "Backup failed", error);
        else statusBar()->showMessage("Backup saved to " + path, 10000);
    }

    void loadBackup() {
        const QString path = QFileDialog::getOpenFileName(this, "Load startup backup", QDir::homePath(), "JSON (*.json)");
        if (path.isEmpty()) return;
        QByteArray bytes;
        QString error;
        if (!readFile(path, &bytes, &error)) { QMessageBox::warning(this, "Load failed", error); return; }
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
        const QJsonObject root = document.object();
        const QString format = root.value("format").toString();
        if (!document.isObject() || (format != "vigilant-1" && format != "bootkeeper-1") ||
            !root.value("userDesktopFiles").isArray() || !root.value("userUnitFiles").isArray() ||
            !root.value("globalDesktopNames").isArray() ||
            !root.value("units").isArray()) {
            QMessageBox::warning(this, "Load failed", "This is not a Vigilant backup.");
            return;
        }
        QMap<QString, QByteArray> files;
        for (const QJsonValue &value : root.value("userDesktopFiles").toArray()) {
            const QJsonObject object = value.toObject();
            const QString name = object.value("name").toString();
            const QByteArray encoded = object.value("data").toString().toLatin1();
            if (!safeDesktopName(name) || encoded.size() > 8 * 1024 * 1024 ||
                QByteArray::fromBase64Encoding(encoded).decodingStatus != QByteArray::Base64DecodingStatus::Ok) {
                QMessageBox::warning(this, "Load failed", "The backup contains an invalid desktop file.");
                return;
            }
            files.insert(name, QByteArray::fromBase64(encoded));
        }
        QSet<QString> globalNames;
        QMap<QString, QByteArray> userUnitFiles;
        for (const QJsonValue &value : root.value("userUnitFiles").toArray()) {
            const QJsonObject object = value.toObject();
            const QString name = object.value("name").toString();
            const QByteArray encoded = object.value("data").toString().toLatin1();
            if (!safeUnitName(name) || encoded.size() > 8 * 1024 * 1024 ||
                QByteArray::fromBase64Encoding(encoded).decodingStatus != QByteArray::Base64DecodingStatus::Ok) {
                QMessageBox::warning(this, "Load failed", "The backup contains an invalid user unit file.");
                return;
            }
            userUnitFiles.insert(name, QByteArray::fromBase64(encoded));
        }
        for (const QJsonValue &value : root.value("globalDesktopNames").toArray()) {
            const QString name = value.toString();
            if (!safeDesktopName(name)) { QMessageBox::warning(this, "Load failed", "Invalid desktop entry name."); return; }
            globalNames.insert(name);
        }
        QList<Entry> units;
        for (const QJsonValue &value : root.value("units").toArray()) {
            const QJsonObject object = value.toObject();
            const QString name = object.value("name").toString();
            const QString scope = object.value("scope").toString();
            if (!safeUnitName(name) || (scope != "user" && scope != "system") || !object.value("enabled").isBool()) {
                QMessageBox::warning(this, "Load failed", "The backup contains an invalid unit.");
                return;
            }
            Entry entry;
            entry.kind = scope == "user" ? Kind::UserUnit : Kind::SystemUnit;
            entry.key = name;
            entry.enabled = object.value("enabled").toBool();
            units.append(entry);
        }
        if (QMessageBox::question(this, "Restore startup backup",
            QString("Restore %1 desktop files, %2 user unit files, and %3 unit states? Existing matching files will be replaced. System unit changes may ask for authentication.")
                .arg(files.size()).arg(userUnitFiles.size()).arg(units.size())) != QMessageBox::Yes) return;

        refresh();
        QStringList failures;
        for (auto it = files.begin(); it != files.end(); ++it) {
            if (!restoreStartupFile(entries_, Kind::Desktop, it.key(), it.value(), &error)) failures.append(error);
        }
        for (const QString &name : globalNames) {
            const QString local = autostartDir() + '/' + name;
            if (!files.contains(name) && (QFileInfo::exists(local) || QFileInfo(local).isSymLink()) &&
                !removeStartupFile(local, &error)) failures.append(error);
        }
        for (auto it = userUnitFiles.begin(); it != userUnitFiles.end(); ++it) {
            if (!restoreStartupFile(entries_, Kind::UserUnit, it.key(), it.value(), &error)) failures.append(error);
        }
        if (!userUnitFiles.isEmpty() && !runProcess(hostExecutable("systemctl"), {"--user", "daemon-reload"}, &error))
            failures.append("User systemd reload: " + error);
        refresh();
        for (const Entry &unit : units) {
            const auto current = std::find_if(entries_.begin(), entries_.end(), [&](const Entry &e) {
                return e.kind == unit.kind && e.key == unit.key;
            });
            if (current == entries_.end()) { failures.append("Unit missing: " + unit.key); continue; }
            if (managedEntry(*current)) { failures.append(unit.key + ": " + managedEntryMessage()); continue; }
            if (current->enabled != unit.enabled && !setUnitEnabled(unit, unit.enabled, &error))
                failures.append(unit.key + ": " + error);
        }
        refresh();
        if (failures.isEmpty()) statusBar()->showMessage("Backup restored", 10000);
        else QMessageBox::warning(this, "Restore incomplete", failures.join("\n"));
    }

    QList<Entry> entries_;
    QTableWidget *table_ = nullptr;
    QLineEdit *search_ = nullptr;
    QComboBox *source_ = nullptr;
    QPushButton *refresh_ = nullptr;
    QPushButton *backup_ = nullptr;
    QPushButton *restore_ = nullptr;
    QPushButton *enable_ = nullptr;
    QPushButton *disable_ = nullptr;
    QPushButton *remove_ = nullptr;
};

} // namespace

#ifndef VIGILANT_TESTING
int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("Vigilant");
    app.setApplicationVersion(VIGILANT_VERSION);
    app.setWindowIcon(QIcon(":/vigilant.png"));
    app.setStyle("Fusion");
    applyTheme(app);
    MainWindow window;
    window.show();
    return app.exec();
}

#endif
