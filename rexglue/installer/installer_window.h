#pragma once

#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProcess;
class QProgressBar;
class QPushButton;
class QSlider;

// Installs Burnout Revenge from a disc image: checks the image against the
// retail release and extracts it, copies the game that came built with the
// installer (its payload) into the chosen directory, writes the settings the
// launcher reads at every start, and creates a desktop shortcut and a menu
// entry. Nothing is compiled on this machine.
class InstallerWindow : public QWidget {
  Q_OBJECT

 public:
  explicit InstallerWindow(QWidget* parent = nullptr);
  ~InstallerWindow() override;

  // Without the window: fill the fields and install at once, quitting with
  // the result. `shortcuts` false leaves the desktop and the menu alone.
  void InstallUnattended(const QString& image, const QString& path, bool bloom, bool blur,
                         bool xenia, bool shortcuts);

 private:
  struct Step {
    QString name;
    int weight = 1;
    std::function<void()> run;
  };

  void BrowseImage();
  void BrowseInstallPath();
  // An installed copy at the install path turns Install into Update: the disc
  // image is not needed, and its xerenge.conf settings are shown to keep.
  void RefreshInstallState();
  void LoadSettings(const QString& path);
  void StartInstall();
  void Refuse(const QString& message);
  void RunNextStep();
  void StepFinished(const QString& error);
  void SetStepProgress(double fraction);
  void SetStatus(const QString& text);
  void SetBusy(bool busy);

  // A step that is a program: its output goes through `on_line`, which may
  // report progress; a non-zero exit fails the step.
  void RunProcess(const QString& program, const QStringList& arguments,
                  std::function<void(const QString&)> on_line,
                  const QString& working_directory = {});
  // A step that is work on another thread; it returns an error or nothing.
  void RunInBackground(std::function<QString(std::function<void(double)>)> work);

  bool LocatePayload(QString* error);
  QString CopyRuntime(const std::function<void(double)>& progress) const;
  // The title updates, downloaded at the end of Install and Update into the
  // game directory among the game's own files. A package recorded here and
  // still present is skipped. A failure is written to the install log, not
  // failed over: the game runs without the update.
  QString DownloadTitleUpdates(const QString& game_dir,
                               const std::function<void(double)>& progress) const;
  static bool IsUsGame(const QString& game_dir);
  QString WriteSettings() const;
  QString CreateShortcuts() const;

  QLineEdit* image_edit_ = nullptr;
  QCheckBox* bloom_box_ = nullptr;
  QCheckBox* blur_box_ = nullptr;
  QCheckBox* xenia_box_ = nullptr;
  // The language set ahead of time (XERENGE_LANGUAGE), windowed, the hacks.
  // The network tab: the name shown to others, local multiplayer, the online server.
  QLineEdit* gamertag_edit_ = nullptr;
  QCheckBox* online_box_ = nullptr;
  QLineEdit* server_edit_ = nullptr;
  QLabel* server_note_ = nullptr;
  bool online_saved_ = false;  // the box as it was before a server address turned it off
  QComboBox* language_combo_ = nullptr;
  QCheckBox* windowed_box_ = nullptr;
  // Keep 16:9: off, a wider screen is filled (widescreen.cpp) instead of barred.
  QCheckBox* aspect_box_ = nullptr;
  // Debug mode: the launcher logs what the debug_* lines of xerenge.conf ask.
  QCheckBox* debug_box_ = nullptr;
  // Where the launcher writes its logs; empty keeps the platform default.
  QLineEdit* log_path_edit_ = nullptr;
  // Those lines as an installed copy had them, kept through an update.
  QString preserved_debug_settings_;
  QCheckBox* async_box_ = nullptr;
  QCheckBox* early_submit_box_ = nullptr;
  QCheckBox* skip_intros_box_ = nullptr;  QCheckBox* packed_vertices_box_ = nullptr;
  QCheckBox* culling_box_ = nullptr;
  QCheckBox* reflection_split_box_ = nullptr;
  QComboBox* resolution_combo_ = nullptr;
  // Shown only when resolution_combo_ is set to "Custom": any WxH in pixels.
  QLineEdit* resolution_custom_edit_ = nullptr;
  QComboBox* anisotropy_combo_ = nullptr;
  QComboBox* grade_combo_ = nullptr;
  QComboBox* aa_combo_ = nullptr;
  QComboBox* sharpen_combo_ = nullptr;
  QSlider* hud_opacity_slider_ = nullptr;
  QLabel* hud_opacity_value_ = nullptr;
  QComboBox* power_combo_ = nullptr;
  // Performance power mode's spin before each vblank, in ms; edited in the
  // conf only, kept by an update.
  QString spin_lead_ms_ = "8";
  // A menu's background video on a screen wider than 16:9: zoom, stretch or
  // box; edited in the conf only, kept by an update.
  QString menu_video_ = "zoom";
  // The music folder (empty: music/ beside the game) and whether the folders
  // in it are read too; edited in the conf only, kept by an update.
  QString music_dir_;
  QString recursive_scan_ = "false";
  QCheckBox* fps_box_ = nullptr;
  QCheckBox* portable_box_ = nullptr;
  QCheckBox* fps30_box_ = nullptr;
  QCheckBox* framegen_box_ = nullptr;
  QCheckBox* crash_interp_box_ = nullptr;
  // The keyboard as a pad: on or off, and a key per pad control (keybind_*).
  QCheckBox* keyboard_box_ = nullptr;
  QList<QPair<QString, QLineEdit*>> key_edits_;
  QLineEdit* path_edit_ = nullptr;
  QProgressBar* progress_ = nullptr;
  QLabel* status_ = nullptr;
  QPushButton* install_button_ = nullptr;

  QList<Step> steps_;
  int step_index_ = 0;
  int weight_done_ = 0;
  int weight_total_ = 1;
  QProcess* process_ = nullptr;

  // Resolved when an installation starts.
  QString image_path_;
  QString install_dir_;
  // What ships with the installer: bin/ (the game and its libraries) and
  // tools/extract-image.
  QString payload_dir_;
  bool bloom_ = false;
  bool blur_ = false;
  bool xenia_ = false;
  // The xerenge.conf lines for everything above but bloom, blur and renderer.
  QString extra_settings_;
  bool shortcuts_ = true;
  QString log_path_;
  bool unattended_ = false;
};
