#pragma once

#include <QElapsedTimer>
#include <QMainWindow>
#include <QPointer>

#include "Config.h"
#include "Engine.h"
#include "Printer.h"
#include "Status.h"

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFontComboBox;
class QLabel;
class QMenu;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QLineEdit;
class QSpinBox;
class QTimer;

namespace ptouch {

class PreviewWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Fills the fields with presentable values for screenshots.
    void demoContent();

protected:
    void changeEvent(QEvent *event) override;

private slots:
    void refresh();
    void chooseArtwork();
    void artworkKindChanged();
    void saveTemplate();
    void saveTemplateFile();
    void openTemplateFile();
    void loadTemplate();
    void manageTemplates();
    void tapeChanged();
    void adoptDetectedTape();
    void detectTape(bool quiet = true);
    void statusArrived(const ptouch::Status &status);
    void doPrint();
    void savePdf();
    void openSetup();
    void insertSymbol();
    void saveDiagnostics();

private:
    QWidget *buildControls();
    Spec collectSpec() const;
    void updateStatusLabel();
    void confirmAndPrint();
    void setBusy(bool busy, const QString &message = QString());
    void restoreSettings();
    void storeSettings() const;
    // 0 switches the background tape check off; see PollChoices.
    void setPollInterval(int seconds);
    // Templates keep everything except the text, which is what usually changes.
    void applySpec(const Spec &spec);
    QMenu *m_templateMenu = nullptr;

    Config m_config;
    Spec m_spec;              // what is previewed, printed and exported (fields filled)
    Spec m_templateSpec;      // as designed, fields still in braces
    // Embedded picture of an opened template file, shown as m_embeddedLabel in
    // the picture field; typing or choosing another picture replaces it.
    QByteArray m_pictureData;
    QByteArray m_pictureFormat;
    QString m_pictureName;
    QString m_embeddedLabel;
    // Artwork beyond the one picture and one code the controls can edit; kept
    // as loaded so saving a template never drops it.
    QList<Artwork> m_extraArtwork;
    QString m_templateName;
    QString dialogDir(const QString &sub) const;
    void updateTemplateState();
    QLabel *m_extraNote = nullptr;
    QPushButton *m_extraRemove = nullptr;
    Layout m_layout;

    PreviewWidget *m_preview = nullptr;
    QPlainTextEdit *m_text = nullptr;
    QPushButton *m_symbolButton = nullptr;
    QComboBox *m_tape = nullptr;
    QLabel *m_tapeStatus = nullptr;
    QPushButton *m_adopt = nullptr;
    QFontComboBox *m_font = nullptr;
    QCheckBox *m_bold = nullptr;
    QCheckBox *m_italic = nullptr;
    QCheckBox *m_autoSize = nullptr;
    QDoubleSpinBox *m_size = nullptr;
    QComboBox *m_align = nullptr;
    QComboBox *m_valign = nullptr;
    QLineEdit *m_lineSizes = nullptr;
    QLineEdit *m_sample = nullptr;
    QDoubleSpinBox *m_lineSpacing = nullptr;
    QCheckBox *m_autoLength = nullptr;
    QDoubleSpinBox *m_length = nullptr;
    QDoubleSpinBox *m_margin = nullptr;
    QCheckBox *m_frame = nullptr;
    QCheckBox *m_mirror = nullptr;
    QCheckBox *m_cut = nullptr;
    QSpinBox *m_copies = nullptr;
    QComboBox *m_artworkKind = nullptr;
    QLineEdit *m_artworkData = nullptr;
    QPushButton *m_artworkBrowse = nullptr;
    QComboBox *m_artworkSide = nullptr;
    QLineEdit *m_picturePath = nullptr;
    QComboBox *m_pictureSide = nullptr;
    QSpinBox *m_pictureScale = nullptr;
    QLabel *m_warning = nullptr;
    QPushButton *m_printButton = nullptr;
    QPushButton *m_pdfButton = nullptr;
    QProgressBar *m_progress = nullptr;

    PrintJob *m_job = nullptr;
    // QPointer, because the worker deletes itself once it is done —
    // a raw pointer would dangle and the destructor could not check it.
    QPointer<StatusWorker> m_worker;
    QTimer *m_poll = nullptr;
    int m_pollSeconds = 20;         // background tape check, 0 = off

    Status m_status;
    double m_detected = 0;          // tape width most recently reported
    QElapsedTimer m_detectedAt;
    bool m_manualTape = false;      // user picked a width themselves
    bool m_settingTape = false;     // suppresses m_manualTape while following along
    bool m_printPending = false;    // check running, print afterwards
    bool m_building = true;
    bool m_demoMode = false;   // screenshots: no printer traffic
};

} // namespace ptouch
