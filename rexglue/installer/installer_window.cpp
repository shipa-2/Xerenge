#include "installer_window.h"

#include "game_icon.h"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QProgressBar>
#include <QSlider>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTextStream>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <QEventLoop>

#include <functional>

namespace {

// The two retail images the recompiled code is made from (see SETUP.md):
// Burnout Revenge (Europe) and Burnout Revenge (USA), and the files
// extract-image writes for each, for its progress.
constexpr const char* kRetailSha256Eu =
    "34c1bd4d549c2c53f29d814fa5e5d1c04c533c5ca0c39e57b6c2538f44ff59b4";
constexpr const char* kRetailSha256Us =
    "7abf689f52b70666ba92052bd157cfcae9ed6290dae298fbf639baa1d169f92b";
constexpr int kImageFilesEu = 832;
constexpr int kImageFilesUs = 803;
// The American image's default.xex. Its code lies where the European one's
// does, but the territory it was built for is compiled into it - the language,
// the PAL or NTSC videos - so it gets a build of its own: the payload's
// bin/burnout_us beside bin/burnout_eu. Told apart by this file rather than the image, so that an
// installation whose image is already extracted is told apart as well.
constexpr const char* kXexSha256Us =
    "5258c75d9ae649ed4fb71d4e2fe8808545db16092cfe764ea1a2504f5aae2e2d";

constexpr const char* kDesktopId = "xerenge-burnout-revenge.desktop";

// The game's title updates (xboxunity.net), put into the game directory at
// the end of Install and Update - among the game's own files, where a build of
// the runtime that applies them looks.
constexpr const char* kTitleUpdates[] = {
    "https://xboxunity.net/Resources/Lib/TitleUpdate.php?tuid=23567",
    "https://xboxunity.net/Resources/Lib/TitleUpdate.php?tuid=20954",
};

// The launcher the shortcuts start (launcher.cpp), from the payload: it reads
// xerenge.conf and starts the game. It replaces the script installs before
// 0.4.8 had by another name, which is removed.
#ifdef Q_OS_WIN
constexpr const char* kExe = ".exe";
constexpr const char* kLauncherExe = "Burnout Revenge.exe";
constexpr const char* kOldLauncher = "Burnout Revenge.cmd";
#else
constexpr const char* kExe = "";
constexpr const char* kLauncherExe = "burnout_revenge";
constexpr const char* kOldLauncher = "burnout-revenge";
#endif

// The environment for the programs the installer runs (extract-image): the
// system's, without what an AppImage sets up for itself - its libraries and
// Qt plugins are not meant for them.
QProcessEnvironment ToolEnvironment() {
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  for (const char* name : {"LD_LIBRARY_PATH", "LD_PRELOAD", "QT_PLUGIN_PATH", "QML2_IMPORT_PATH",
                           "QT_QPA_PLATFORM_PLUGIN_PATH", "PYTHONHOME", "PYTHONPATH"}) {
    env.remove(name);
  }
  // Restore what the AppImage runtime saved, if it did.
  if (env.contains("APPIMAGE_ORIGINAL_LD_LIBRARY_PATH")) {
    env.insert("LD_LIBRARY_PATH", env.value("APPIMAGE_ORIGINAL_LD_LIBRARY_PATH"));
  }
  return env;
}

// The pad controls the keyboard can stand in for: the game's keybind_* setting,
// the label shown, and the key given to it by default.
struct PadControl {
  const char* setting;
  const char* label;
  const char* key;
};
constexpr PadControl kPadControls[] = {
    {"keybind_a", "A", "Space"},
    {"keybind_b", "B", "Backspace"},
    {"keybind_x", "X", "E"},
    {"keybind_y", "Y", "R"},
    {"keybind_left_shoulder", "Left bumper (LB)", "Q"},
    {"keybind_right_shoulder", "Right bumper (RB)", "F"},
    {"keybind_left_trigger", "Left trigger (LT) - brake", "S"},
    {"keybind_right_trigger", "Right trigger (RT) - accelerate", "W"},
    {"keybind_lstick_up", "Left stick up", ""},
    {"keybind_lstick_down", "Left stick down", ""},
    {"keybind_lstick_left", "Left stick left - steer", "A"},
    {"keybind_lstick_right", "Left stick right - steer", "D"},
    {"keybind_lstick_press", "Left stick press", "C"},
    {"keybind_rstick_up", "Right stick up", "I"},
    {"keybind_rstick_down", "Right stick down", "K"},
    {"keybind_rstick_left", "Right stick left", "J"},
    {"keybind_rstick_right", "Right stick right", "L"},
    {"keybind_rstick_press", "Right stick press", "V"},
    {"keybind_dpad_up", "D-pad up", "Up"},
    {"keybind_dpad_down", "D-pad down", "Down"},
    {"keybind_dpad_left", "D-pad left", "Left"},
    {"keybind_dpad_right", "D-pad right", "Right"},
    {"keybind_start", "Start", "Enter"},
    {"keybind_back", "Back", "Escape"},
    {"keybind_guide", "Guide", ""},
};

// A key as the game's keybind settings name it, or empty for a key they do
// not know. A bare Shift, Ctrl or Alt is never a key there - the game matches
// modifiers exactly, so one alone could never fire - but held with another key
// it is written as a prefix: "Shift+W".
QString GameKeyName(const QKeyEvent* event) {
  const int key = event->key();
  const bool keypad = event->modifiers() & Qt::KeypadModifier;
  QString name;
  if (key >= Qt::Key_A && key <= Qt::Key_Z) {
    name = QChar('A' + (key - Qt::Key_A));
  } else if (key >= Qt::Key_0 && key <= Qt::Key_9) {
    name = (keypad ? QString("Numpad") : QString()) + QChar('0' + (key - Qt::Key_0));
  } else if (key >= Qt::Key_F1 && key <= Qt::Key_F24) {
    name = QString("F%1").arg(key - Qt::Key_F1 + 1);
  } else {
    switch (key) {
      case Qt::Key_Space: name = "Space"; break;
      case Qt::Key_Return: name = "Enter"; break;
      case Qt::Key_Enter: name = keypad ? "NumpadEnter" : "Enter"; break;
      case Qt::Key_Tab: name = "Tab"; break;
      case Qt::Key_Backspace: name = "Backspace"; break;
      case Qt::Key_Escape: name = "Escape"; break;
      case Qt::Key_Delete: name = "Delete"; break;
      case Qt::Key_Insert: name = "Insert"; break;
      case Qt::Key_Home: name = "Home"; break;
      case Qt::Key_End: name = "End"; break;
      case Qt::Key_PageUp: name = "PageUp"; break;
      case Qt::Key_PageDown: name = "PageDown"; break;
      case Qt::Key_Left: name = "Left"; break;
      case Qt::Key_Right: name = "Right"; break;
      case Qt::Key_Up: name = "Up"; break;
      case Qt::Key_Down: name = "Down"; break;
      case Qt::Key_Minus: name = keypad ? "NumpadMinus" : "Minus"; break;
      case Qt::Key_Plus: name = keypad ? "NumpadPlus" : "Plus"; break;
      case Qt::Key_Equal: name = "Plus"; break;
      case Qt::Key_Asterisk: name = "NumpadStar"; break;
      case Qt::Key_Slash: name = keypad ? "NumpadSlash" : "Slash"; break;
      case Qt::Key_Comma: name = "Comma"; break;
      case Qt::Key_Period: name = "Period"; break;
      case Qt::Key_Semicolon: name = "Semicolon"; break;
      case Qt::Key_Backslash: name = "Backslash"; break;
      case Qt::Key_BracketLeft: name = "LBracket"; break;
      case Qt::Key_BracketRight: name = "RBracket"; break;
      case Qt::Key_Apostrophe: name = "Quote"; break;
      case Qt::Key_QuoteLeft: name = "Backtick"; break;
      case Qt::Key_CapsLock: name = "CapsLock"; break;
      default: return {};
    }
  }
  QString prefix;
  if (event->modifiers() & Qt::ControlModifier) prefix += "Ctrl+";
  if (event->modifiers() & Qt::AltModifier) prefix += "Alt+";
  if (event->modifiers() & Qt::ShiftModifier) prefix += "Shift+";
  return prefix + name;
}

// A field that takes the key pressed in it rather than text. Several keys for
// one control can still be typed into xerenge.conf by hand ("A,Left").
class KeyEdit : public QLineEdit {
 public:
  using QLineEdit::QLineEdit;

  // Called with the key's name when one is pressed in the field.
  std::function<void(const QString&)> on_captured;

 protected:
  void keyPressEvent(QKeyEvent* event) override {
    const QString name = GameKeyName(event);
    if (!name.isEmpty()) {
      setText(name);
      if (on_captured) {
        on_captured(name);
      }
    }
    event->accept();
  }
};

// The keys of a keybind value: "A,Left" -> {A, Left}.
QStringList BindKeys(const QString& value) {
  QStringList keys;
  for (const QString& key : value.split(',', Qt::SkipEmptyParts)) {
    keys.append(key.trimmed());
  }
  return keys;
}

QString DefaultInstallDir() {
  return QDir::home().filePath("Games/Burnout Revenge");
}

QString CopyFile(const QString& from, const QString& to) {
  QFile::remove(to);
  QFile source(from);
  if (!source.copy(to)) {
    // What usually stands in the way on Windows: the game still running, its
    // files in use, or a folder the installer may not write to (GitHub #65).
    return QObject::tr("Could not copy %1 to %2 (%3). Close the game if it is running; a folder "
                       "such as Program Files needs the installer run as administrator, or "
                       "choose a folder of your own.")
        .arg(from, to, source.errorString());
  }
  // Keep the permissions: the game and its libraries must stay executable.
  QFile::setPermissions(to, QFile::permissions(from));
  return {};
}

// Every file under `from`, as paths relative to it.
QStringList FilesUnder(const QString& from) {
  QStringList files;
  QDirIterator it(from, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    files.append(QDir(from).relativeFilePath(it.next()));
  }
  return files;
}

// Why the last WriteText failed, as the system put it.
QString g_write_error;

// Through a file beside it renamed over it: the game, which writes what its
// menu changes into xerenge.conf, never reads half of one.
bool WriteText(const QString& path, const QString& text, bool executable) {
  // Written beside it and put in its place, so a cut-off write leaves the old
  // file; where that cannot be done - the file open elsewhere or read-only, a
  // file system without the replacing rename (GitHub #41) - written in place.
  QSaveFile file(path);
  bool written = file.open(QIODevice::WriteOnly | QIODevice::Text) && file.write(text.toUtf8()) >= 0 && file.commit();
  if (!written) {
    g_write_error = file.errorString();
    QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::WriteOwner | QFileDevice::WriteUser);
    QFile direct(path);
    written = direct.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text) &&
              direct.write(text.toUtf8()) == qint64(text.toUtf8().size());
    if (!written) {
      g_write_error = direct.errorString();
      return false;
    }
  }
  if (executable) {
    QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::ExeOwner |
                                    QFileDevice::ExeGroup | QFileDevice::ExeOther);
  }
  return true;
}

// The key of a `key = value` line of xerenge.conf, empty for any other line.
QString ConfKey(const QString& line) {
  const QString text = line.trimmed();
  const int equals = text.indexOf('=');
  return text.startsWith('#') || equals <= 0 ? QString() : text.left(equals).trimmed();
}

// One line for install.log, of what went another way than planned.
void AppendLog(const QString& log_path, const QString& line) {
  QFile log(log_path);
  if (!log_path.isEmpty() && log.open(QIODevice::Append | QIODevice::Text)) {
    log.write((line + "\n").toUtf8());
  }
}

}  // namespace

InstallerWindow::InstallerWindow(QWidget* parent) : QWidget(parent) {
  setWindowTitle(tr("Burnout Revenge - Xerenge installer"));
  setMinimumWidth(720);

  // Two tabs over the progress and the button: the install itself, and the
  // keyboard controls.
  auto* outer = new QVBoxLayout(this);
  auto* tabs = new QTabWidget;
  outer->addWidget(tabs);
  auto* setup_page = new QWidget;
  auto* layout = new QVBoxLayout(setup_page);
  tabs->addTab(setup_page, tr("Install"));

  // The disc image.
  layout->addWidget(new QLabel(tr("Select game ISO")));
  auto* image_row = new QHBoxLayout;
  image_edit_ = new QLineEdit;
  image_edit_->setPlaceholderText(tr("Burnout Revenge (Europe or USA) disc image, .iso"));
  auto* image_browse = new QToolButton;
  image_browse->setText("...");
  image_row->addWidget(image_edit_);
  image_row->addWidget(image_browse);
  layout->addLayout(image_row);
  connect(image_browse, &QToolButton::clicked, this, &InstallerWindow::BrowseImage);

  layout->addSpacing(12);

  // Off unless ticked.
  bloom_box_ = new QCheckBox(tr("Bloom on"));
  blur_box_ = new QCheckBox(tr("Blur on"));
  xenia_box_ = new QCheckBox(tr("Xenia render"));
  bloom_box_->setToolTip(tr("Sky bloom and the low-resolution gaussian blur."));
  blur_box_->setToolTip(tr("Motion blur and radial blur."));
  xenia_box_->setToolTip(tr("Draw with the Xenos backend (Xenia's renderer) instead of plume."));
  layout->addWidget(bloom_box_);
  layout->addWidget(blur_box_);
  layout->addWidget(xenia_box_);
#ifdef Q_OS_MACOS
  // Xenia's renderer drew a black picture when tried on a Mac; MoltenVK reports
  // no geometry shaders and no way to turn primitive restart off. plume is the
  // only one offered there.
  xenia_box_->setVisible(false);
#endif

  windowed_box_ = new QCheckBox(tr("Windowed"));
  windowed_box_->setToolTip(tr("Run in a window. Fullscreen otherwise."));
  layout->addWidget(windowed_box_);
  aspect_box_ = new QCheckBox(tr("Keep 16:9"));
  aspect_box_->setToolTip(
      tr("The frame keeps the console's 16:9 shape, with black bars on a wider screen. Off, the "
         "game fills a wider screen: you see more to either side, with nothing stretched, and "
         "the interface stays in the middle at 16:9."));
  aspect_box_->setChecked(true);
  layout->addWidget(aspect_box_);
  debug_box_ = new QCheckBox(tr("Debug mode"));
  debug_box_->setToolTip(tr("Detailed logs, for reporting a problem. What is logged is set by the "
                            "debug_* lines in xerenge.conf."));
  layout->addWidget(debug_box_);
  portable_box_ = new QCheckBox(tr("Portable"));
  portable_box_->setToolTip(tr("The saves, the caches and the logs in the game's folder too (userdata, cache, "
                               "logs), so the game moves as a whole - an SD card from one machine to "
                               "another. Off, they go to your user profile."));
  layout->addWidget(portable_box_);

  // Where the launcher writes burnout.log and launcher.log; empty keeps the
  // platform default (SETUP.md has it per platform).
  auto* log_path_row = new QHBoxLayout;
  log_path_row->addWidget(new QLabel(tr("Log folder")));
  log_path_edit_ = new QLineEdit;
  log_path_edit_->setPlaceholderText(tr("default location"));
  log_path_edit_->setToolTip(tr("Where burnout.log and launcher.log are written. Leave empty for "
                                "the default location (see SETUP.md)."));
  auto* log_path_browse = new QToolButton;
  log_path_browse->setText("...");
  connect(log_path_browse, &QToolButton::clicked, this, [this] {
    const QString path = QFileDialog::getExistingDirectory(this, tr("Log folder"),
                                                            log_path_edit_->text());
    if (!path.isEmpty()) {
      log_path_edit_->setText(path);
    }
  });
  log_path_row->addWidget(log_path_edit_, 1);
  log_path_row->addWidget(log_path_browse);
  layout->addLayout(log_path_row);

  // The game asks for its language at every start unless one is set here.
  auto* language_row = new QHBoxLayout;
  language_row->addWidget(new QLabel(tr("Language")));
  language_combo_ = new QComboBox;
  language_combo_->addItem(tr("Ask at every start"), QString());
  language_combo_->addItem("English", "0");
  language_combo_->addItem("English (US)", "1");
  language_combo_->addItem("Espa\u00f1ol", "5");
  language_combo_->addItem("Nederlands", "10");
  language_combo_->addItem("Svenska", "11");
  language_combo_->addItem("Suomi", "12");
  language_combo_->setCurrentIndex(1);
  language_row->addWidget(language_combo_, 1);
  layout->addLayout(language_row);

  // Hacks: folded away, each trading something for speed on a slow machine.
  auto* hacks_toggle = new QToolButton;
  hacks_toggle->setText(tr("Hacks"));
  hacks_toggle->setCheckable(true);
  hacks_toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  hacks_toggle->setArrowType(Qt::RightArrow);
  hacks_toggle->setAutoRaise(true);
  layout->addWidget(hacks_toggle);
  auto* hacks = new QWidget;
  auto* hacks_layout = new QVBoxLayout(hacks);
  hacks_layout->setContentsMargins(18, 0, 0, 0);
  async_box_ = new QCheckBox(tr("Asynchronous presentation"));
  async_box_->setToolTip(tr("The game starts its next frame while the GPU still draws this one. "
                            "Faster; once showed a black frame now and then."));
  hacks_layout->addWidget(async_box_);
  early_submit_box_ = new QCheckBox(tr("Early submit"));
  early_submit_box_->setToolTip(
      tr("The frame goes to the GPU before the game waits for the display to take the next "
         "one, so the two overlap. About 50 -> 60 fps in a race on a Ryzen 5 4500U."));
  early_submit_box_->setChecked(true);
  hacks_layout->addWidget(early_submit_box_);
  packed_vertices_box_ = new QCheckBox(tr("Packed vertices"));
  packed_vertices_box_->setToolTip(
      tr("Only the vertex data each shader reads goes to the GPU, not a layout wide enough "
         "for every shader. Less memory traffic; turn off if models look broken."));
  packed_vertices_box_->setChecked(true);
  hacks_layout->addWidget(packed_vertices_box_);
  culling_box_ = new QCheckBox(tr("Back-face culling"));
  culling_box_->setToolTip(
      tr("Skip the faces the game culls itself, as the console does. Experimental."));
  hacks_layout->addWidget(culling_box_);
  reflection_split_box_ = new QCheckBox(tr("Reflections in turns"));
  reflection_split_box_->setToolTip(
      tr("Redraw two of the car reflection's six sides a frame, in turn, rather than all six. "
         "Faster on a weak GPU; reflections lag a little."));
  hacks_layout->addWidget(reflection_split_box_);
  skip_intros_box_ = new QCheckBox(tr("Skip intros"));
  skip_intros_box_->setToolTip(
      tr("The publisher and developer logo clips at startup play to their end without a way to "
         "skip them - and they can freeze a moment in (a known bug). Off, the intros play as on "
         "the console."));
  skip_intros_box_->setChecked(true);
  hacks_layout->addWidget(skip_intros_box_);
  auto* resolution_row = new QHBoxLayout;
  resolution_row->addWidget(new QLabel(tr("Render resolution")));
  resolution_combo_ = new QComboBox;
  resolution_combo_->addItem(tr("The window's"), QString());
  resolution_combo_->addItem("1600x900", "1600x900");
  resolution_combo_->addItem("1280x720", "1280x720");
  resolution_combo_->addItem("960x540", "960x540");
  resolution_combo_->addItem("854x480", "854x480");
  resolution_combo_->addItem("640x360", "640x360");
  resolution_combo_->addItem(tr("Custom"), "custom");
  resolution_combo_->setToolTip(tr("Draw the frame at this size and scale it onto the window. "
                                   "1280x720 is the size the game renders at on the console."));
  resolution_row->addWidget(resolution_combo_, 1);
  resolution_custom_edit_ = new QLineEdit;
  resolution_custom_edit_->setPlaceholderText(tr("e.g. 2560x1440"));
  resolution_custom_edit_->setValidator(
      new QRegularExpressionValidator(QRegularExpression("\\d{1,5}x\\d{1,5}"), resolution_custom_edit_));
  resolution_custom_edit_->setToolTip(tr("Any width and height in pixels, as WIDTHxHEIGHT."));
  resolution_custom_edit_->setVisible(false);
  resolution_row->addWidget(resolution_custom_edit_, 1);
  connect(resolution_combo_, &QComboBox::currentIndexChanged, this, [this] {
    resolution_custom_edit_->setVisible(resolution_combo_->currentData().toString() == "custom");
  });
  hacks_layout->addLayout(resolution_row);
  auto* anisotropy_row = new QHBoxLayout;
  anisotropy_row->addWidget(new QLabel(tr("Anisotropic filtering")));
  anisotropy_combo_ = new QComboBox;
  anisotropy_combo_->addItem(tr("Off"), "off");
  anisotropy_combo_->addItem("4x", "4");
  anisotropy_combo_->addItem("8x", "8");
  anisotropy_combo_->setCurrentIndex(2);
  anisotropy_combo_->setToolTip(tr("Keeps the road sharp into the distance. The game asks for "
                                   "8x; 4x looks nearly the same and costs a weak GPU less; "
                                   "off is fastest."));
  anisotropy_row->addWidget(anisotropy_combo_, 1);
  hacks_layout->addLayout(anisotropy_row);
  auto* grade_row = new QHBoxLayout;
  grade_row->addWidget(new QLabel(tr("Colour grading")));
  grade_combo_ = new QComboBox;
  grade_combo_->addItem(tr("As on the console"), "1");
  grade_combo_->addItem(tr("Half"), "0.5");
  grade_combo_->addItem(tr("Off"), "0");
  grade_combo_->setCurrentIndex(0);
  grade_combo_->setToolTip(tr("The game's colour grading, which gives the picture its "
                              "yellow-brown cast. Half keeps some of its mood; off shows the "
                              "colours as drawn."));
  grade_row->addWidget(grade_combo_, 1);
  hacks_layout->addLayout(grade_row);
  auto* aa_row = new QHBoxLayout;
  aa_row->addWidget(new QLabel(tr("Anti-aliasing")));
  aa_combo_ = new QComboBox;
  aa_combo_->addItem(tr("Off (as on the console)"), "off");
  aa_combo_->addItem("FXAA", "fxaa");
  aa_combo_->addItem("SMAA", "smaa");
  aa_combo_->setCurrentIndex(0);
  aa_combo_->setToolTip(tr("Smooths the jagged edges of the picture. A pass over the finished "
                           "frame: cheap, but it softens it a little, the interface included. "
                           "SMAA is three passes: it costs more and softens less."));
  aa_row->addWidget(aa_combo_, 1);
  hacks_layout->addLayout(aa_row);
  auto* sharpen_row = new QHBoxLayout;
  sharpen_row->addWidget(new QLabel(tr("Sharpening")));
  sharpen_combo_ = new QComboBox;
  sharpen_combo_->addItem(tr("Off"), "0");
  sharpen_combo_->addItem(tr("Light"), "0.3");
  sharpen_combo_->addItem(tr("Medium"), "0.6");
  sharpen_combo_->addItem(tr("Strong"), "1");
  sharpen_combo_->setCurrentIndex(0);
  sharpen_combo_->setToolTip(tr("Contrast adaptive sharpening (AMD's CAS) over the finished "
                                "frame, which brings back the detail that anti-aliasing or a "
                                "smaller render size takes. Costs a weak GPU very little."));
  sharpen_row->addWidget(sharpen_combo_, 1);
  hacks_layout->addLayout(sharpen_row);
  auto* hud_opacity_row = new QHBoxLayout;
  hud_opacity_row->addWidget(new QLabel(tr("HUD opacity")));
  hud_opacity_slider_ = new QSlider(Qt::Horizontal);
  hud_opacity_slider_->setRange(0, 100);
  hud_opacity_slider_->setSingleStep(5);
  hud_opacity_slider_->setPageStep(10);
  hud_opacity_slider_->setTickInterval(10);
  hud_opacity_slider_->setValue(100);
  hud_opacity_slider_->setToolTip(
      tr("How visible the race HUD (speedometer, boost bar, rating) is, 0 to 100 percent. "
         "Turning it down reduces the burn-in risk on an OLED screen; menus stay fully visible."));
  hud_opacity_value_ = new QLabel(tr("%1%").arg(hud_opacity_slider_->value()));
  connect(hud_opacity_slider_, &QSlider::valueChanged, this, [this](int value) {
    hud_opacity_value_->setText(tr("%1%").arg(value));
  });
  hud_opacity_row->addWidget(hud_opacity_slider_, 1);
  hud_opacity_row->addWidget(hud_opacity_value_);
  hacks_layout->addLayout(hud_opacity_row);
  auto* power_row = new QHBoxLayout;
  power_row->addWidget(new QLabel(tr("Power mode")));
  power_combo_ = new QComboBox;
  power_combo_->addItem(tr("Stock"), "stock");
  power_combo_->addItem(tr("Performance"), "performance");
  power_combo_->setToolTip(
      tr("Stock sleeps between frames, and the CPU clocks down: a handheld such as the Steam "
         "Deck dips below sixty now and then. Performance spins the last few milliseconds "
         "before each frame (spin_lead_ms in xerenge.conf, 8 by default) for a steady sixty, "
         "at a few watts more."));
  power_row->addWidget(power_combo_, 1);
  hacks_layout->addLayout(power_row);
  fps_box_ = new QCheckBox(tr("Frame counter"));
  fps_box_->setToolTip(tr("Frames per second in the top left corner."));
  hacks_layout->addWidget(fps_box_);
  fps30_box_ = new QCheckBox(tr("30 fps lock"));
  fps30_box_->setToolTip(
      tr("An even thirty frames a second, for a machine that cannot hold sixty: each frame "
         "runs two of the game's logic steps, as Crash mode does on the console."));
  hacks_layout->addWidget(fps30_box_);
  framegen_box_ = new QCheckBox(tr("Frame generation (120 Hz)"));
  framegen_box_->setToolTip(
      tr("For a 120 Hz screen: a frame drawn between each two of the game's, the picture a frame "
         "behind. The game runs at its sixty as ever (thirty in Crash mode); on a machine "
         "without the power to spare it switches itself off."));
  hacks_layout->addWidget(framegen_box_);
  crash_interp_box_ = new QCheckBox(tr("Smooth Crash mode (60 fps)"));
  crash_interp_box_->setToolTip(
      tr("Crash mode runs at thirty frames a second, as on the console: a frame drawn between "
         "each two of its frames makes it sixty. The game itself is untouched; nowhere else is "
         "affected."));
  crash_interp_box_->setChecked(true);
  hacks_layout->addWidget(crash_interp_box_);
  hacks->setVisible(false);
  layout->addWidget(hacks);
  connect(hacks_toggle, &QToolButton::toggled, this, [hacks, hacks_toggle](bool open) {
    hacks->setVisible(open);
    hacks_toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
  });

  layout->addSpacing(12);

  // Where it goes.
  layout->addWidget(new QLabel(tr("Install path")));
  auto* path_row = new QHBoxLayout;
  path_edit_ = new QLineEdit(DefaultInstallDir());
  auto* path_browse = new QToolButton;
  path_browse->setText("...");
  path_row->addWidget(path_edit_);
  path_row->addWidget(path_browse);
  layout->addLayout(path_row);
  connect(path_browse, &QToolButton::clicked, this, &InstallerWindow::BrowseInstallPath);

  layout->addStretch(1);

  // The keyboard as a pad.
  auto* keys_page = new QWidget;
  auto* keys_layout = new QVBoxLayout(keys_page);
  keyboard_box_ = new QCheckBox(tr("Play with the keyboard"));
  keyboard_box_->setToolTip(tr("The keyboard stands in for a pad. A connected pad still works."));
  keys_layout->addWidget(keyboard_box_);
  auto* hint = new QLabel(tr("Click a field and press a key. Several keys for one control can "
                             "be written into xerenge.conf by hand, comma separated."));
  hint->setWordWrap(true);
  keys_layout->addWidget(hint);
  auto* grid = new QGridLayout;
  int row = 0;
  for (const PadControl& control : kPadControls) {
    auto* edit = new KeyEdit(QString::fromLatin1(control.key));
    edit->setClearButtonEnabled(true);
    // Two columns of controls, so the tab is not taller than the install one.
    constexpr int kRows = (int(std::size(kPadControls)) + 1) / 2;
    const int column = (row / kRows) * 2;
    grid->addWidget(new QLabel(tr(control.label)), row % kRows, column);
    grid->addWidget(edit, row % kRows, column + 1);
    key_edits_.append({QString::fromLatin1(control.setting), edit});
    ++row;
  }
  // One key, one control: a key held for two controls presses both buttons at
  // once, and the menus take neither (V on both A and the right stick press
  // left A dead in them). A key chosen for a control is taken off any other,
  // and a key still on two - from a hand-edited xerenge.conf - shows in red.
  for (const auto& [setting, edit] : key_edits_) {
    auto* key_edit = static_cast<KeyEdit*>(edit);
    key_edit->on_captured = [this, key_edit](const QString& name) {
      for (const auto& [other_setting, other] : key_edits_) {
        if (other == key_edit) {
          continue;
        }
        QStringList keys = BindKeys(other->text());
        if (keys.removeAll(name) > 0) {
          other->setText(keys.join(','));
        }
      }
    };
    connect(edit, &QLineEdit::textChanged, this, [this] {
      QMap<QString, int> uses;
      for (const auto& [setting, other] : key_edits_) {
        for (const QString& key : BindKeys(other->text())) {
          ++uses[key];
        }
      }
      for (const auto& [setting, other] : key_edits_) {
        bool shared = false;
        for (const QString& key : BindKeys(other->text())) {
          shared = shared || uses.value(key) > 1;
        }
        other->setStyleSheet(shared ? "color: #d03030;" : QString());
        other->setToolTip(shared ? tr("This key is on another control as well.") : QString());
      }
    });
  }
  keys_layout->addLayout(grid);
  keys_layout->addStretch(1);
  for (const auto& [setting, edit] : key_edits_) {
    edit->setEnabled(false);
  }
  connect(keyboard_box_, &QCheckBox::toggled, this, [this](bool on) {
    for (const auto& [setting, edit] : key_edits_) {
      edit->setEnabled(on);
    }
  });
  tabs->addTab(keys_page, tr("Controls"));

  // The network tab, second: the name shown to others, local multiplayer, and the online server.
  auto* network_page = new QWidget;
  auto* network_layout = new QVBoxLayout(network_page);
  auto* gamertag_row = new QHBoxLayout;
  gamertag_row->addWidget(new QLabel(tr("Gamertag")));
  gamertag_edit_ = new QLineEdit;
  gamertag_edit_->setMaxLength(15);
  gamertag_edit_->setPlaceholderText(tr("Player"));
  gamertag_edit_->setValidator(
      new QRegularExpressionValidator(QRegularExpression("[A-Za-z0-9_-]*"), gamertag_edit_));
  gamertag_edit_->setToolTip(tr("Your name online: up to 15 letters, digits, - and _."));
  gamertag_row->addWidget(gamertag_edit_, 1);
  network_layout->addLayout(gamertag_row);

  online_box_ = new QCheckBox(tr("Local multiplayer"));
  online_box_->setToolTip(
      tr("Turns the online menus on. Every copy of the game on your network runs a lobby of its own; "
         "the games one player creates show up for the others, and any player can host."));
  network_layout->addWidget(online_box_);

  auto* server_row = new QHBoxLayout;
  server_row->addWidget(new QLabel(tr("Server address")));
  server_edit_ = new QLineEdit;
  server_edit_->setPlaceholderText(tr("empty: no server, local multiplayer only"));
  // Filled in on a new install, and over an empty address of an installed copy.
  server_edit_->setText(QStringLiteral("94639.snk.wtf"));
  server_edit_->setValidator(
      new QRegularExpressionValidator(QRegularExpression("[A-Za-z0-9._-]*"), server_edit_));
  server_edit_->setToolTip(tr("The online server, 94639.snk.wtf: everyone plays there. "
                              "With an address the game plays online through that server, and local "
                              "multiplayer is off."));
  server_row->addWidget(server_edit_, 1);
  network_layout->addLayout(server_row);

  server_note_ = new QLabel;
  server_note_->setWordWrap(true);
  network_layout->addWidget(server_note_);
  network_layout->addStretch(1);
  // A server address replaces local multiplayer: the box is off and not to be ticked while it is set.
  const auto sync_network = [this] {
    const bool server = !server_edit_->text().trimmed().isEmpty();
    if (server && online_box_->isEnabled()) {
      online_saved_ = online_box_->isChecked();
      online_box_->setChecked(false);
    } else if (!server && !online_box_->isEnabled()) {
      online_box_->setChecked(online_saved_);
    }
    online_box_->setEnabled(!server);
    server_note_->setText(server ? tr("Playing online through the server %1; local multiplayer is off.")
                                       .arg(server_edit_->text().trimmed())
                                 : tr("Local multiplayer finds the games of the other copies on your "
                                      "network. To play through a server, enter its address."));
  };
  connect(server_edit_, &QLineEdit::textChanged, this, sync_network);
  sync_network();
  tabs->insertTab(1, network_page, tr("Network"));

  layout = outer;
  layout->addSpacing(12);

  progress_ = new QProgressBar;
  progress_->setRange(0, 1000);
  progress_->setValue(0);
  progress_->setTextVisible(false);
  layout->addWidget(progress_);

  status_ = new QLabel(tr("Ready."));
  status_->setAlignment(Qt::AlignCenter);
  status_->setWordWrap(true);
  layout->addWidget(status_);

  install_button_ = new QPushButton(tr("Install"));
  layout->addWidget(install_button_);
  connect(install_button_, &QPushButton::clicked, this, &InstallerWindow::StartInstall);
  connect(path_edit_, &QLineEdit::textChanged, this, &InstallerWindow::RefreshInstallState);
  RefreshInstallState();
}

InstallerWindow::~InstallerWindow() {
  if (process_) {
    process_->kill();
    process_->waitForFinished(2000);
  }
}

void InstallerWindow::InstallUnattended(const QString& image, const QString& path, bool bloom,
                                        bool blur, bool xenia, bool shortcuts) {
  unattended_ = true;
  image_edit_->setText(image);
  path_edit_->setText(path);
  bloom_box_->setChecked(bloom);
  blur_box_->setChecked(blur);
  xenia_box_->setChecked(xenia);
  shortcuts_ = shortcuts;
  StartInstall();
}

void InstallerWindow::BrowseImage() {
  const QString path = QFileDialog::getOpenFileName(
      this, tr("Select the game's disc image"), QDir::homePath(),
      tr("Disc images (*.iso);;All files (*)"));
  if (!path.isEmpty()) {
    image_edit_->setText(path);
  }
}

void InstallerWindow::BrowseInstallPath() {
  const QString path = QFileDialog::getExistingDirectory(this, tr("Install into"),
                                                         path_edit_->text());
  if (!path.isEmpty()) {
    path_edit_->setText(path);
  }
}

void InstallerWindow::RefreshInstallState() {
  const QDir install(QDir(path_edit_->text().trimmed()).absolutePath());
  const bool installed = QFileInfo::exists(install.filePath("game/default.xex")) &&
                         QFileInfo::exists(install.filePath("xerenge.conf"));
  static QString loaded_from;
  if (installed && loaded_from != install.path()) {
    loaded_from = install.path();
    LoadSettings(install.filePath("xerenge.conf"));
  } else if (!installed) {
    loaded_from.clear();
  }
  install_button_->setText(installed ? tr("Update") : tr("Install"));
  image_edit_->setEnabled(!installed);
  SetStatus(installed ? tr("The game is installed here: Update replaces the program, downloads any missing "
                           "title updates, and keeps the game files and these settings. No disc image is needed.")
                      : tr("Ready."));
}

// The settings of an installed copy, back into the controls, so an update
// writes them out again as they were unless changed here.
void InstallerWindow::LoadSettings(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return;
  }
  preserved_debug_settings_.clear();
  QMap<QString, QString> values;
  while (!file.atEnd()) {
    const QString line = QString::fromUtf8(file.readLine()).trimmed();
    if (line.isEmpty() || line.startsWith('#')) {
      continue;
    }
    const int equals = line.indexOf('=');
    if (equals > 0) {
      values.insert(line.left(equals).trimmed(), line.mid(equals + 1).trimmed());
      if (line.startsWith("debug_")) {
        preserved_debug_settings_ += line + "\n";
      }
    }
  }
  const auto flag = [&](const char* key, QCheckBox* box) {
    if (values.contains(key)) {
      box->setChecked(values.value(key) == "true");
    }
  };
  const auto choice = [&](const char* key, QComboBox* combo) {
    if (values.contains(key)) {
      const int index = combo->findData(values.value(key));
      if (index >= 0) {
        combo->setCurrentIndex(index);
      }
    }
  };
  flag("bloom", bloom_box_);
  flag("motion_blur", blur_box_);
  if (values.contains("renderer")) {
    xenia_box_->setChecked(values.value("renderer") == "xenos");
  }
  flag("windowed", windowed_box_);
  flag("aspect_16_9", aspect_box_);
  flag("debug", debug_box_);
  if (values.contains("log_path")) {
    log_path_edit_->setText(values.value("log_path"));
  }
  choice("language", language_combo_);
  if (values.contains("gamertag")) {
    gamertag_edit_->setText(values.value("gamertag"));
  }
  flag("online", online_box_);
  // An empty address (an install from before the server, or one cleared) is moved to
  // the server: everyone plays on the one server.
  if (!values.value("lobby_server").trimmed().isEmpty()) {
    server_edit_->setText(values.value("lobby_server"));
  }
  flag("async_present", async_box_);
  flag("early_submit", early_submit_box_);
  flag("packed_vertices", packed_vertices_box_);
  flag("culling", culling_box_);
  flag("reflection_split", reflection_split_box_);
  flag("skip_intros", skip_intros_box_);
  if (values.contains("render_resolution")) {
    const QString value = values.value("render_resolution");
    const int index = resolution_combo_->findData(value);
    if (index >= 0) {
      resolution_combo_->setCurrentIndex(index);
    } else if (!value.isEmpty()) {
      resolution_combo_->setCurrentIndex(resolution_combo_->findData("custom"));
      resolution_custom_edit_->setText(value);
    }
    resolution_custom_edit_->setVisible(resolution_combo_->currentData().toString() == "custom");
  }
  choice("anisotropy", anisotropy_combo_);
  choice("colour_grade", grade_combo_);
  choice("aa", aa_combo_);
  choice("sharpen", sharpen_combo_);
  choice("power_mode", power_combo_);
  if (values.contains("spin_lead_ms")) {
    spin_lead_ms_ = values.value("spin_lead_ms");
  }
  if (values.contains("menu_video")) {
    menu_video_ = values.value("menu_video");
  }
  hud_opacity_slider_->setValue(values.value("hud_opacity", "100").toInt());
  if (values.contains("music_dir")) {
    music_dir_ = values.value("music_dir");
  }
  if (values.contains("recursive_scan")) {
    recursive_scan_ = values.value("recursive_scan");
  }
  flag("fps_counter", fps_box_);
  flag("portable", portable_box_);
  flag("fps_30", fps30_box_);
  flag("frame_generation", framegen_box_);
  flag("crash_interpolation", crash_interp_box_);
  flag("keyboard", keyboard_box_);
  for (const auto& [setting, edit] : key_edits_) {
    if (values.contains(setting)) {
      edit->setText(values.value(setting));
    }
  }
}

void InstallerWindow::SetStatus(const QString& text) {
  if (unattended_ && text != status_->text()) {
    QTextStream(stdout) << text << Qt::endl;
  }
  status_->setText(text);
}

void InstallerWindow::SetBusy(bool busy) {
  for (QWidget* w : {static_cast<QWidget*>(image_edit_), static_cast<QWidget*>(path_edit_),
                     static_cast<QWidget*>(bloom_box_), static_cast<QWidget*>(blur_box_),
                     static_cast<QWidget*>(xenia_box_), static_cast<QWidget*>(install_button_)}) {
    w->setEnabled(!busy);
  }
}

// Where the built game that ships with the installer is: payload/ beside it,
// inside the AppImage under usr/share/xerenge/payload, or in the macOS app's
// Contents/Resources/payload. XERENGE_PAYLOAD names another one (a CI package
// unpacked by hand, say).
bool InstallerWindow::LocatePayload(QString* error) {
  const QDir here(QCoreApplication::applicationDirPath());
  QStringList candidates;
  if (const QString env = qEnvironmentVariable("XERENGE_PAYLOAD"); !env.isEmpty()) {
    candidates.append(env);
  }
  candidates.append(here.filePath("payload"));
  candidates.append(here.filePath("../share/xerenge/payload"));
  candidates.append(here.filePath("../Resources/payload"));
  payload_dir_.clear();
  for (const QString& candidate : candidates) {
    if (QFileInfo::exists(QDir(candidate).filePath(QString("bin/burnout_eu") + kExe))) {
      payload_dir_ = QDir(candidate).absolutePath();
      return true;
    }
  }
  *error = tr("The game files that come with the installer were not found (looked in %1).")
               .arg(candidates.join(", "));
  return false;
}

void InstallerWindow::Refuse(const QString& message) {
  if (unattended_) {
    QTextStream(stderr) << message << Qt::endl;
    QCoreApplication::exit(1);
    return;
  }
  QMessageBox::warning(this, windowTitle(), message);
}

void InstallerWindow::StartInstall() {
  image_path_ = image_edit_->text().trimmed();
  install_dir_ = QDir(path_edit_->text().trimmed()).absolutePath();
  bloom_ = bloom_box_->isChecked();
  blur_ = blur_box_->isChecked();
#ifdef Q_OS_MACOS
  xenia_ = false;
#else
  xenia_ = xenia_box_->isChecked();
#endif
  {
    QString extra;
    QTextStream out(&extra);
    out << "# Fullscreen unless true\n"
        << "windowed = " << (windowed_box_->isChecked() ? "true" : "false") << "\n"
        << "# The console's 16:9 with black bars on a wider screen; false: the game widens to fill it\n"
        << "aspect_16_9 = " << (aspect_box_->isChecked() ? "true" : "false") << "\n"
        << "# Widened, the video behind a menu: zoom (fills the width, top and bottom cut),\n"
        << "# stretch (fills it, too wide) or box (16:9, the menu runs past it into the bars)\n"
        << "menu_video = " << menu_video_ << "\n"
        << "# Your own music for Song Manager (LT): the folder (empty: music beside the game)\n"
        << "music_dir = " << music_dir_ << "\n"
        << "# true: the folders inside it are read too\n"
        << "recursive_scan = " << recursive_scan_ << "\n"
        << "# The name shown to others online (empty: Player)\n"
        << "gamertag = " << gamertag_edit_->text().trimmed() << "\n"
        << "# Local multiplayer: the copies on one network find each other's games\n"
        << "online = "
        << ((server_edit_->text().trimmed().isEmpty() ? online_box_->isChecked() : online_saved_) ? "true"
                                                                                                    : "false")
        << "\n"
        << "# The online server (host or IP); set, it is the only lobby and local multiplayer is off\n"
        << "lobby_server = " << server_edit_->text().trimmed() << "\n"
        << "# The language set ahead of time (empty: the game asks at every start)\n"
        << "language = " << language_combo_->currentData().toString() << "\n"
        << "# Hacks\n"
        << "async_present = " << (async_box_->isChecked() ? "true" : "false") << "\n"
        << "early_submit = " << (early_submit_box_->isChecked() ? "true" : "false") << "\n"
        << "packed_vertices = " << (packed_vertices_box_->isChecked() ? "true" : "false") << "\n"
        << "culling = " << (culling_box_->isChecked() ? "true" : "false") << "\n"
        << "reflection_split = " << (reflection_split_box_->isChecked() ? "true" : "false") << "\n"
        << "skip_intros = " << (skip_intros_box_->isChecked() ? "true" : "false") << "\n"
        << "render_resolution = "
        << (resolution_combo_->currentData().toString() == "custom"
                ? resolution_custom_edit_->text().trimmed()
                : resolution_combo_->currentData().toString())
        << "\n"
        << "anisotropy = " << anisotropy_combo_->currentData().toString() << "\n"
        << "# How much of the game's colour grading (its yellow cast) is kept: 1, 0.5 or 0\n"
        << "colour_grade = " << grade_combo_->currentData().toString() << "\n"
        << "# Anti-aliasing: off, fxaa or smaa; sharpening: 0 (off) to 1\n"
        << "aa = " << aa_combo_->currentData().toString() << "\n"
        << "sharpen = " << sharpen_combo_->currentData().toString() << "\n"
        << "# How visible the race HUD is, 0 to 100 percent (lower helps against OLED burn-in)\n"
        << "hud_opacity = " << hud_opacity_slider_->value() << "\n"
        << "# How the game waits for each frame: stock, or performance (a steadier 60 fps,\n"
        << "# more power), which spins the last spin_lead_ms (0 to 16) before it\n"
        << "power_mode = " << power_combo_->currentData().toString() << "\n"
        << "spin_lead_ms = " << spin_lead_ms_ << "\n"
        << "fps_counter = " << (fps_box_->isChecked() ? "true" : "false") << "\n"
        << "fps_30 = " << (fps30_box_->isChecked() ? "true" : "false") << "\n"
        << "frame_generation = " << (framegen_box_->isChecked() ? "true" : "false") << "\n"
        << "crash_interpolation = " << (crash_interp_box_->isChecked() ? "true" : "false") << "\n"
        << "# The saves, the caches and the logs in this folder too (userdata, cache, logs)\n"
        << "portable = " << (portable_box_->isChecked() ? "true" : "false") << "\n"
        << "# The keyboard as a pad, and a key (or several, comma separated) per control\n"
        << "keyboard = " << (keyboard_box_->isChecked() ? "true" : "false") << "\n";
    for (const auto& [setting, edit] : key_edits_) {
      out << setting << " = " << edit->text().trimmed() << "\n";
    }
    out << "# Debug mode: detailed logs for reporting a problem. They go to\n"
        << "# ~/.local/state/xerenge-burnout (Linux) or %LOCALAPPDATA%\\xerenge-burnout (Windows)\n"
        << "# unless log_path below names a folder of its own.\n"
        << "debug = " << (debug_box_->isChecked() ? "true" : "false") << "\n"
        << "# Where burnout.log and launcher.log are written (empty: the default above)\n"
        << "log_path = " << log_path_edit_->text().trimmed() << "\n"
        << "# What debug mode logs. Edited here only; an update keeps these lines.\n"
        << "#   debug_log_level: trace, debug, info, warn, error\n"
        << "#   debug_gpu_trace: the renderer's per-draw and per-frame diagnostics (large)\n"
        << "#   debug_movie_trace: the video player's states\n"
        << "#   debug_pipeline_log: every render pipeline built\n"
        << "#   debug_vertex_trace: vertex attributes that come out as NaN or absurd, and then who writes those vertices (on unless false)\n"
        << "#   debug_constant_trace: shader constants (object and bone matrices) that are NaN or absurd, and who writes them (off unless true)\n"
        << "#   debug_video_gpu: 0 turns menu video into RGB on the CPU, 3 (the default) on the GPU; empty: the default\n"
        << "#   debug_noisy: the per-frame log lines as well (very large)\n";
    if (!preserved_debug_settings_.isEmpty()) {
      out << preserved_debug_settings_;
    } else {
      out << "debug_log_level = debug\n"
          << "debug_gpu_trace = true\n"
          << "debug_movie_trace = false\n"
          << "debug_pipeline_log = false\n"
          << "debug_vertex_trace = true\n"
          << "debug_constant_trace = false\n"
          << "debug_video_gpu = \n"
          << "debug_noisy = false\n";
    }
    out.flush();
    extra_settings_ = extra;
  }

  QString error;
  if (!LocatePayload(&error)) {
    Refuse(error);
    return;
  }
  const QString game_dir = QDir(install_dir_).filePath("game");
  const bool extracted = QFileInfo::exists(QDir(game_dir).filePath("default.xex"));
  if (!extracted && !QFileInfo(image_path_).isFile()) {
    Refuse(tr("Select the game's disc image first."));
    return;
  }
  if (!QDir().mkpath(install_dir_)) {
    Refuse(tr("Cannot create %1.").arg(install_dir_));
    return;
  }
  // Found out before the long steps, not at the end of them (GitHub #59, #65):
  // a folder the installer may not write to - Program Files without
  // administrator rights, a folder an antivirus guards.
  {
    QFile probe(QDir(install_dir_).filePath(".xerenge-write-test"));
    if (!probe.open(QIODevice::WriteOnly)) {
      Refuse(tr("Cannot write into %1 (%2). Run the installer as administrator, choose another "
                "folder, or allow the installer in your antivirus (Windows Security: "
                "Ransomware protection > Controlled folder access).")
                 .arg(install_dir_, probe.errorString()));
      return;
    }
    probe.close();
    probe.remove();
  }
  log_path_ = QDir(install_dir_).filePath("install.log");
  QFile::remove(log_path_);

  steps_.clear();
  // The disc image, checked against the retail hash, into <install>/game.
  if (!extracted) {
    steps_.append({tr("Extracting the disc image"), 30, [this, game_dir] {
                     const QRegularExpression checking("checking the image:\\s*(\\d+)%");
                     const QRegularExpression written("files written:\\s*(\\d+)");
                     const QString extract_tool =
                         QDir(payload_dir_).filePath(QString("tools/extract-image") + kExe);
                     if (!QFileInfo::exists(extract_tool)) {
                       StepFinished(tr("%1 is missing").arg(extract_tool));
                       return;
                     }
                     auto image_files = std::make_shared<int>(kImageFilesEu);
                     RunProcess(extract_tool,
                                {"--sha256", kRetailSha256Eu, "--sha256", kRetailSha256Us,
                                 image_path_, game_dir},
                                [this, checking, written, image_files](const QString& line) {
                                  if (auto m = checking.match(line); m.hasMatch()) {
                                    SetStepProgress(0.5 * m.captured(1).toInt() / 100.0);
                                    SetStatus(tr("Checking the disc image: %1%")
                                                  .arg(m.captured(1)));
                                  } else if (line.contains(kRetailSha256Us)) {
                                    *image_files = kImageFilesUs;
                                  } else if (auto w = written.match(line); w.hasMatch()) {
                                    const int files = w.captured(1).toInt();
                                    const int total = *image_files;
                                    SetStepProgress(0.5 + 0.5 * std::min(files, total) /
                                                              double(total));
                                    SetStatus(tr("Extracting: %1 of %2 files")
                                                  .arg(files)
                                                  .arg(total));
                                  }
                                });
                   }});
  }
  steps_.append({tr("Copying the game"), 3, [this] {
                   if (!log_path_.isEmpty()) {
                     QFile log(log_path_);
                     if (log.open(QIODevice::Append | QIODevice::Text)) {
                       const bool usa = IsUsGame(QDir(install_dir_).filePath("game"));
                       log.write(QString("\ncopying the game built for the %1 release\n")
                                     .arg(usa ? "American" : "European")
                                     .toUtf8());
                     }
                   }
                   RunInBackground([this](std::function<void(double)> progress) {
                     return CopyRuntime(progress);
                   });
                 }});
  steps_.append({tr("Writing the settings"), 1, [this] {
                   // The folder mods are put in (MODDING.md), there to be found
                   // beside the game's own files.
                   QDir().mkpath(QDir(install_dir_).filePath("game/mods"));
                   StepFinished(WriteSettings());
                 }});
  if (shortcuts_) {
    steps_.append({tr("Creating the shortcuts"), 1, [this] { StepFinished(CreateShortcuts()); }});
  }
  // Last: the title updates, into the game directory.
  steps_.append({tr("Downloading title updates"), 2, [this, game_dir] {
                  RunInBackground([this, game_dir](std::function<void(double)> progress) {
                    return DownloadTitleUpdates(game_dir, progress);
                  });
                }});

  weight_total_ = 0;
  for (const Step& step : steps_) {
    weight_total_ += step.weight;
  }
  weight_done_ = 0;
  step_index_ = 0;
  progress_->setValue(0);
  SetBusy(true);
  RunNextStep();
}

void InstallerWindow::RunNextStep() {
  if (step_index_ >= steps_.size()) {
    progress_->setValue(progress_->maximum());
#ifdef Q_OS_MACOS
    SetStatus(tr("Installed. Start Burnout Revenge from Launchpad or from Applications in your "
                 "home folder."));
#else
    SetStatus(tr("Installed. Start Burnout Revenge from the desktop shortcut or the "
                 "applications menu."));
#endif
    SetBusy(false);
    if (unattended_) {
      QCoreApplication::exit(0);
    }
    return;
  }
  SetStatus(steps_[step_index_].name + "...");
  SetStepProgress(0.0);
  steps_[step_index_].run();
}

void InstallerWindow::StepFinished(const QString& error) {
  if (!error.isEmpty()) {
    SetStatus(tr("%1 failed: %2").arg(steps_[step_index_].name, error) +
              (log_path_.isEmpty() ? QString() : tr("\nFull output: %1").arg(log_path_)));
    SetBusy(false);
    if (unattended_) {
      QCoreApplication::exit(1);
      return;
    }
    QMessageBox::critical(this, windowTitle(), status_->text());
    return;
  }
  weight_done_ += steps_[step_index_].weight;
  ++step_index_;
  RunNextStep();
}

void InstallerWindow::SetStepProgress(double fraction) {
  if (step_index_ >= steps_.size()) {
    return;
  }
  fraction = std::clamp(fraction, 0.0, 1.0);
  const double done = weight_done_ + steps_[step_index_].weight * fraction;
  progress_->setValue(int(progress_->maximum() * done / std::max(weight_total_, 1)));
}

void InstallerWindow::RunProcess(const QString& program, const QStringList& arguments,
                                 std::function<void(const QString&)> on_line,
                                 const QString& working_directory) {
  process_ = new QProcess(this);
  process_->setProcessChannelMode(QProcess::MergedChannels);
  process_->setProcessEnvironment(ToolEnvironment());
  if (!log_path_.isEmpty()) {
    QFile log(log_path_);
    if (log.open(QIODevice::Append | QIODevice::Text)) {
      log.write(QString("\n$ %1 %2\n").arg(program, arguments.join(' ')).toUtf8());
    }
  }
  if (!working_directory.isEmpty()) {
    process_->setWorkingDirectory(working_directory);
  }
  auto pending = std::make_shared<QString>();
  auto last_line = std::make_shared<QString>();
  connect(process_, &QProcess::readyRead, this, [this, pending, last_line, on_line] {
    const QByteArray chunk = process_->readAll();
    if (!log_path_.isEmpty()) {
      QFile log(log_path_);
      if (log.open(QIODevice::Append)) {
        log.write(chunk);
      }
    }
    *pending += QString::fromUtf8(chunk);
    // The scripts report progress on one line rewritten with \r.
    static const QRegularExpression breaks("[\r\n]");
    QStringList lines = pending->split(breaks);
    *pending = lines.takeLast();
    for (const QString& line : lines) {
      if (!line.trimmed().isEmpty()) {
        *last_line = line.trimmed();
      }
      on_line(line);
    }
  });
  connect(process_, &QProcess::finished, this,
          [this, last_line](int code, QProcess::ExitStatus status) {
            process_->deleteLater();
            process_ = nullptr;
            if (status != QProcess::NormalExit || code != 0) {
              StepFinished(last_line->isEmpty() ? tr("exit code %1").arg(code) : *last_line);
            } else {
              StepFinished({});
            }
          });
  connect(process_, &QProcess::errorOccurred, this, [this, program](QProcess::ProcessError e) {
    if (e == QProcess::FailedToStart && process_) {
      process_->deleteLater();
      process_ = nullptr;
      StepFinished(tr("could not start %1").arg(program));
    }
  });
  process_->start(program, arguments);
}

void InstallerWindow::RunInBackground(std::function<QString(std::function<void(double)>)> work) {
  auto* watcher = new QFutureWatcher<QString>(this);
  connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher] {
    const QString error = watcher->result();
    watcher->deleteLater();
    StepFinished(error);
  });
  const auto report = [this](double fraction) {
    QMetaObject::invokeMethod(this, [this, fraction] { SetStepProgress(fraction); },
                              Qt::QueuedConnection);
  };
  watcher->setFuture(QtConcurrent::run([work, report] { return work(report); }));
}

// The game and what it loads - the executable, the SDK's runtime library and
// the GPU plugins beside it (the SDK looks for them there) - as the payload's
// bin/ has them.
//
// The payload carries the game twice, burnout_eu and burnout_us - built from
// the European and the American default.xex; the one for the extracted disc
// is installed as bin/burnout, the other is left out. The libraries are the
// SDK's, and the same for both.
QString InstallerWindow::CopyRuntime(const std::function<void(double)>& progress) const {
  const QDir from(QDir(payload_dir_).filePath("bin"));
  const QDir to(QDir(install_dir_).filePath("bin"));
  const QString game = QString("burnout") + kExe;
  const QString game_eu = QString("burnout_eu") + kExe;
  const QString game_us = QString("burnout_us") + kExe;
  const bool us = IsUsGame(QDir(install_dir_).filePath("game"));
  const QString chosen = from.filePath(us ? game_us : game_eu);
  if (us && !QFileInfo::exists(chosen)) {
    return tr("the disc is the American release, and this installer carries the game built "
              "for the European one only (%1 is missing)")
        .arg(chosen);
  }
  const QStringList files = FilesUnder(from.absolutePath());
  if (files.isEmpty()) {
    return tr("%1 is empty").arg(from.absolutePath());
  }
  for (int i = 0; i < files.size(); ++i) {
    if (files[i] == game_eu || files[i] == game_us) {
      continue;
    }
    const QString target = to.filePath(files[i]);
    if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
      return tr("cannot create directories in %1").arg(install_dir_);
    }
    const QString source = from.filePath(files[i]);
    if (const QString error = CopyFile(source, target); !error.isEmpty()) {
      return error;
    }
    progress(double(i + 1) / files.size());
  }
  if (!QDir().mkpath(to.absolutePath())) {
    return tr("cannot create directories in %1").arg(install_dir_);
  }
  return CopyFile(chosen, to.filePath(game));
}

// Whether the extracted game is the American release, by its default.xex.
bool InstallerWindow::IsUsGame(const QString& game_dir) {
  QFile xex(QDir(game_dir).filePath("default.xex"));
  if (!xex.open(QIODevice::ReadOnly)) {
    return false;
  }
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!hash.addData(&xex)) {
    return false;
  }
  return hash.result().toHex() == kXexSha256Us;
}

QString InstallerWindow::DownloadTitleUpdates(const QString& game_dir,
                                              const std::function<void(double)>& progress) const {
  constexpr int kCount = int(sizeof(kTitleUpdates) / sizeof(kTitleUpdates[0]));
  const QString record_path = QDir(game_dir).filePath(".xerenge-title-updates");
  QMap<QString, QString> installed;
  QFile record(record_path);
  if (record.open(QIODevice::ReadOnly | QIODevice::Text)) {
    while (!record.atEnd()) {
      const QString line = QString::fromUtf8(record.readLine()).trimmed();
      const int tab = line.indexOf('\t');
      if (tab > 0) {
        installed.insert(line.left(tab), line.mid(tab + 1));
      }
    }
  }
  const auto save_record = [&] {
    QSaveFile out(record_path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
      return;
    }
    for (auto it = installed.constBegin(); it != installed.constEnd(); ++it) {
      out.write(QStringLiteral("%1\t%2\n").arg(it.key(), it.value()).toUtf8());
    }
    out.commit();
  };
  for (int i = 0; i < kCount; ++i) {
    const QUrl url(QString::fromLatin1(kTitleUpdates[i]));
    const QString id = url.query();
    const QString existing = installed.value(id);
    if (!existing.isEmpty() && QFileInfo(QDir(game_dir).filePath(existing)).size() > 0) {
      progress(double(i + 1) / kCount);
      continue;
    }
    QString name;
    QByteArray body;
    // curl first: it ships with Windows 10 and up, macOS and the common
    // Linuxes, and its TLS does not ride on Qt's backends - a Qt without one
    // fails every request with "TLS initialization failed".
    const QString tmp =
        QDir(QDir::tempPath()).filePath(QStringLiteral("xerenge-tu-%1.bin").arg(i));
    const QString hdr = tmp + QStringLiteral(".hdr");
    QProcess curl;
    curl.start(QStringLiteral("curl"),
               {QStringLiteral("-sfL"), QStringLiteral("--retry"), QStringLiteral("2"),
                QStringLiteral("-o"), tmp, QStringLiteral("-D"), hdr, url.toString()});
    if (curl.waitForStarted(5000) && curl.waitForFinished(120000) && curl.exitCode() == 0) {
      QFile file(tmp);
      if (file.open(QIODevice::ReadOnly)) {
        body = file.readAll();
      }
      QFile headers(hdr);
      if (headers.open(QIODevice::ReadOnly)) {
        static const QRegularExpression filename_rx(QStringLiteral("filename=([^;\r\n]+)"));
        const auto match = filename_rx.match(QString::fromLatin1(headers.readAll()));
        if (match.hasMatch()) {
          name = match.captured(1).trimmed().remove('"');
        }
      }
    }
    QFile::remove(tmp);
    QFile::remove(hdr);
    if (body.isEmpty()) {
      // No curl or it failed: Qt's network stack, for what TLS backend it
      // has.
      QNetworkAccessManager network;
      QNetworkRequest request(url);
      request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                           QNetworkRequest::NoLessSafeRedirectPolicy);
      QNetworkReply* reply = network.get(request);
      QEventLoop wait;
      QObject::connect(reply, &QNetworkReply::finished, &wait, &QEventLoop::quit);
      QObject::connect(reply, &QNetworkReply::downloadProgress, &wait,
                       [this, i, progress](qint64 bytes, qint64 total) {
                         const double part = total > 0 ? double(bytes) / total : 0.0;
                         progress((i + part) / kCount);
                       });
      wait.exec();
      body = reply->readAll();
      const auto error = reply->error();
      const QString error_text = reply->errorString();
      const QByteArray disposition = reply->rawHeader("Content-Disposition");
      static const QRegularExpression filename_rx2(QStringLiteral("filename=([^;]+)"));
      if (const auto match = filename_rx2.match(QString::fromLatin1(disposition)); match.hasMatch()) {
        name = match.captured(1).trimmed().remove('"');
      }
      reply->deleteLater();
      if (error != QNetworkReply::NoError) {
        if (!log_path_.isEmpty()) {
          QFile log(log_path_);
          if (log.open(QIODevice::Append | QIODevice::Text)) {
            log.write(QStringLiteral("\ntitle update %1: %2\n")
                          .arg(url.toString(), error_text)
                          .toUtf8());
          }
        }
        continue;
      }
    }
    if (name.isEmpty()) {
      name = QStringLiteral("tu_%1.bin").arg(url.query());
      name.remove(QStringLiteral("tuid="));
    }
    QSaveFile out(QDir(game_dir).filePath(name));
    if (!out.open(QIODevice::WriteOnly)) {
      continue;
    }
    out.write(body);
    if (!out.commit()) {
      continue;
    }
    installed.insert(id, name);
    save_record();
    if (!log_path_.isEmpty()) {
      QFile log(log_path_);
      if (log.open(QIODevice::Append | QIODevice::Text)) {
        log.write(QStringLiteral("\ntitle update %1 -> %2 (%3 bytes)\n")
                      .arg(url.toString(), name)
                      .arg(body.size())
                      .toUtf8());
      }
    }
    progress(double(i + 1) / kCount);
  }
  progress(1.0);
  return {};
}

QString InstallerWindow::WriteSettings() const {
  const QDir install(install_dir_);
  QString settings =
      QString("# Burnout Revenge (Xerenge) settings, read by the launcher at every start.\n"
              "# true or false\n"
              "bloom = %1\n"
              "motion_blur = %2\n"
              "# plume (this project's renderer) or xenos (Xenia's)\n"
              "renderer = %3\n"
              "# Windows, plume: render_api = d3d12 draws through Direct3D 12 instead of Vulkan\n")
          .arg(bloom_ ? "true" : "false", blur_ ? "true" : "false", xenia_ ? "xenos" : "plume") +
      extra_settings_;
  // What the file has that nothing here wrote - set in the game's menu, or by
  // hand - is kept, as the file has it now.
  QSet<QString> written;
  for (const QString& line : settings.split('\n')) {
    written.insert(ConfKey(line));
  }
  QString kept;
  QFile old(install.filePath("xerenge.conf"));
  if (old.open(QIODevice::ReadOnly | QIODevice::Text)) {
    while (!old.atEnd()) {
      const QString line = QString::fromUtf8(old.readLine()).trimmed();
      const QString key = ConfKey(line);
      if (!key.isEmpty() && !written.contains(key)) {
        kept += line + "\n";
      }
    }
  }
  if (!kept.isEmpty()) {
    settings += "# Kept as they were: set in the game's menu, or by hand\n" + kept;
  }
  if (!WriteText(install.filePath("xerenge.conf"), settings, false)) {
    return tr("cannot write %1 (%2)").arg(install.filePath("xerenge.conf"), g_write_error);
  }
  QFile::remove(install.filePath(kOldLauncher));
  if (const QString error = CopyFile(QDir(payload_dir_).filePath(kLauncherExe), install.filePath(kLauncherExe));
      !error.isEmpty()) {
    return error;
  }
  return {};
}

QString InstallerWindow::CreateShortcuts() const {
  const QDir install(install_dir_);
  const QString launcher = install.filePath(kLauncherExe);
#ifndef Q_OS_WIN
  // The game's icon is made here, from the logo in the game files just
  // installed (game_icon.h). Another release of the disc may not have it in
  // the same place: then the shortcut gets the stand-in below, the log says
  // why, and the installation goes on.
  QString icon_error;
  const QImage logo = ReadGameLogo(install.filePath("game"), &icon_error);
#endif
#ifdef Q_OS_WIN
  // On Windows QFile::link makes a .lnk shortcut: one in the Start menu's
  // programs and one on the desktop.
  for (const auto location :
       {QStandardPaths::ApplicationsLocation, QStandardPaths::DesktopLocation}) {
    const QString dir = QStandardPaths::writableLocation(location);
    if (dir.isEmpty() || !QDir().mkpath(dir)) {
      continue;
    }
    const QString shortcut = QDir(dir).filePath("Burnout Revenge.lnk");
    QFile::remove(shortcut);
    if (!QFile::link(launcher, shortcut)) {
      return tr("cannot create %1").arg(shortcut);
    }
  }
  return {};
#elif defined(Q_OS_MACOS)
  // On a Mac a small app in ~/Applications that runs the launcher, so the game
  // starts from Launchpad, Spotlight or the Dock without a terminal. The game
  // category is what lets macOS turn on Game Mode for it in fullscreen.
  const QString applications =
      QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation);
  if (applications.isEmpty() || !QDir().mkpath(applications)) {
    return tr("no applications directory to put the app in");
  }
  const QDir app(QDir(applications).filePath("Burnout Revenge.app"));
  QDir(app).removeRecursively();
  if (!QDir().mkpath(app.filePath("Contents/MacOS")) ||
      !QDir().mkpath(app.filePath("Contents/Resources"))) {
    return tr("cannot create %1").arg(app.absolutePath());
  }
  const QString plist = QString(
                            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                            "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                            "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                            "<plist version=\"1.0\">\n<dict>\n"
                            "  <key>CFBundleExecutable</key><string>burnout-revenge</string>\n"
                            "  <key>CFBundleIdentifier</key><string>%1</string>\n"
                            "  <key>CFBundleName</key><string>Burnout Revenge</string>\n"
                            "  <key>CFBundlePackageType</key><string>APPL</string>\n"
                            "  <key>CFBundleIconFile</key><string>xerenge</string>\n"
                            "  <key>LSApplicationCategoryType</key>"
                            "<string>public.app-category.racing-games</string>\n"
                            "  <key>NSHighResolutionCapable</key><true/>\n"
                            "</dict>\n</plist>\n")
                            .arg("xerenge.burnout-revenge");
  if (!WriteText(app.filePath("Contents/Info.plist"), plist, false)) {
    return tr("cannot write %1").arg(app.filePath("Contents/Info.plist"));
  }
  const QString run = QString("#!/bin/sh\nexec \"%1\" \"$@\"\n").arg(launcher);
  if (!WriteText(app.filePath("Contents/MacOS/burnout-revenge"), run, true)) {
    return tr("cannot write %1").arg(app.filePath("Contents/MacOS/burnout-revenge"));
  }
  const QString icns = app.filePath("Contents/Resources/xerenge.icns");
  if (!logo.isNull()) {
    icon_error = WriteGameIcns(logo, icns);
  }
  if (!icon_error.isEmpty()) {
    AppendLog(log_path_, QString("icon: %1; using the installer's").arg(icon_error));
    // The installer's own icon, when it was packed with one.
    const QString icon =
        QDir(QCoreApplication::applicationDirPath()).filePath("../Resources/xerenge.icns");
    if (QFileInfo::exists(icon)) {
      CopyFile(icon, icns);
    }
  }
  return {};
#else
  // Beside the launcher; the desktop entry names it by its path.
  QString icon = install.filePath("burnout-revenge.png");
  if (!logo.isNull()) {
    icon_error = WriteGameIconPng(logo, icon);
  }
  if (!icon_error.isEmpty()) {
    // Xerenge's own icon, from the installer's resources; the desktop's games
    // icon only if even that cannot be written.
    const QImage stand_in = QImage(":/icons/xerenge.png").scaled(256, 256, Qt::IgnoreAspectRatio,
                                                                  Qt::SmoothTransformation);
    if (!stand_in.isNull() && stand_in.save(icon, "PNG")) {
      AppendLog(log_path_, QString("icon: %1; using Xerenge's").arg(icon_error));
    } else {
      AppendLog(log_path_, QString("icon: %1; using the desktop's games icon").arg(icon_error));
      icon = "applications-games";
    }
  }
  const QString entry = QString(
                            "[Desktop Entry]\n"
                            "Type=Application\n"
                            "Name=Burnout Revenge\n"
                            "Comment=Burnout Revenge, recompiled (Xerenge)\n"
                            "Exec=\"%1\"\n"
                            "Path=%2\n"
                            "Icon=%3\n"
                            "Terminal=false\n"
                            "Categories=Game;\n")
                            .arg(launcher, install_dir_, icon);

  // The applications menu.
  const QString applications =
      QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation);
  if (applications.isEmpty() || !QDir().mkpath(applications)) {
    return tr("no applications directory to put the menu entry in");
  }
  const QString menu_entry = QDir(applications).filePath(kDesktopId);
  if (!WriteText(menu_entry, entry, true)) {
    return tr("cannot write %1").arg(menu_entry);
  }
  QProcess::execute("update-desktop-database", {applications});

  // The desktop, where there is one.
  const QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
  if (!desktop.isEmpty() && QDir().mkpath(desktop)) {
    const QString shortcut = QDir(desktop).filePath(kDesktopId);
    if (!WriteText(shortcut, entry, true)) {
      return tr("cannot write %1").arg(shortcut);
    }
    // GNOME will not start a desktop file it has not been told to trust.
    QProcess::execute("gio", {"set", shortcut, "metadata::trusted", "true"});
  }
  return {};
#endif
}
