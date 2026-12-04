#pragma once
#include "plots.hpp"
#include <QFutureWatcher>
#include <QMainWindow>
#include <QSet>
#include <QTimer>
#include <atomic>

class QTreeWidget;
class QTableWidget;
class QTabWidget;
class QTabBar;
class QDockWidget;
class QComboBox;
class QProgressBar;
class QLabel;
class QToolBar;
class QLineEdit;
class QDoubleSpinBox;
class QSpinBox;
class Window : public QMainWindow {
  public:
    explicit Window(QWidget* parent = nullptr);
    ~Window() override;
    const Project& project() const {
        return project_;
    }
    std::shared_ptr<Results> results() const {
        return results_;
    }
    void setProject(Project project);
    void recalculate();
    void runScene();
    bool calculating() const {
        return sceneBusy_;
    }
    bool analyzing() const { return project_.mode == 0 && (analysisRunning_ || debounce_.isActive()); }
    bool optimizing() const { return optimizationBusy_; }
    void writeExamples(const QString& directory);

  protected:
    void closeEvent(QCloseEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

  private:
    Project project_;
    std::shared_ptr<Results> results_;
    QTreeWidget* tree_;
    QTableWidget *surfaces_, *objects_, *sources_;
    QTabWidget *views_, *editors_;
    QTabBar* modes_;
    QWidget* ribbon_;
    QDockWidget *navigator_, *editorDock_, *detectorDock_;
    QWidget* editorPage_ = nullptr;
    PlotWidget* detectorPlot_;
    QToolBar* plotBar_;
    QLineEdit* treeSearch_;
    QDoubleSpinBox* scaleBox_;
    QSpinBox* displayRays_;
    QLabel *scaleLabel_, *displayLabel_, *layoutRaysLabel_;
    QSpinBox* layoutRays_;
    QSet<int> hidden_;
    bool uiReady_ = false;
    bool sceneBusy_ = false, sceneJobObsolete_ = false;
    bool analysisRunning_ = false, analysisPending_ = false;
    size_t analysisRevision_ = 0;
    QFutureWatcher<std::shared_ptr<Results>> analysisWatcher_;
    std::shared_ptr<std::atomic<bool>> analysisCancel_ = std::make_shared<std::atomic<bool>>(false);
    bool optimizationBusy_ = false;
    bool advancedSurfaces_ = false;
    QComboBox *fieldBox_, *detectorBox_;
    QProgressBar* progress_;
    QLabel* status_;
    QTimer debounce_;
    QFutureWatcher<optics::SceneTrace> watcher_;
    QFutureWatcher<std::pair<optics::SequentialSystem, optics::OptimizationResult>> optimizationWatcher_;
    std::shared_ptr<std::atomic<bool>> cancel_;
    std::shared_ptr<std::atomic<bool>> optimizationCancel_ = std::make_shared<std::atomic<bool>>(false);
    size_t revision_ = 0, jobRevision_ = 0;
    bool building_ = false, dirty_ = false;
    int selected_ = 0, field_ = 0;
    QString path_, lastProjectDirectory_;
    QList<QByteArray> undo_, redo_;
    void buildRibbon();
    void fitRibbon();
    void openExamples();
    void parkWorkspace();
    void activateWorkspace();
    void showEditor();
    void filterTree();
    void properties(int column);
    void editCoating();
    void editPolarization();
    void thermalFocusReport();
    void thermalConfigurations();
    void thermalGeometryOptimization();
    void solveParameter(int column);
    void sourceProperties(int column);
    void rebuildEditors();
    void rebuildTree();
    void changeMode(int);
    void selectRow(int);
    void checkpoint();
    void changed(bool rebuild = true);
    void undo(bool redo = false);
    void addView(View);
    void openAnalysisWindow(View);
    QJsonArray sequentialViewState() const;
    void updatePlots();
    void editSurface(int, int);
    void editObject(int, int);
    void editSource(int, int);
    void parameters();
    void editFields();
    void calculationParameters();
    void catalog();
    void manualMaterial();
    void importCatalog();
    void addObject(optics::ObjectKind);
    void addSource(optics::SourceShape);
    void removeRow();
    void copySurfaces();
    void pasteSurfaces();
    void removeSurfaces();
    void autoApertures();
    bool addSurface();
    void addLens();
    void moveSurface(int);
    void autofocus(bool allFields = false);
    void coordinates();
    void surfaceShape();
    void designStudies(bool tolerances=false);
    void firstOrderReport();
    void optimize(bool configured = false);
    void optimizationSettings();
    void rayReport();
    void paraxialReport();
    void prescription();
    void exportCSV();
    void exportDetectorStatistics();
    void save(bool as = false);
    void open();
    bool mayDiscard();
    void error(const std::exception&);
};
