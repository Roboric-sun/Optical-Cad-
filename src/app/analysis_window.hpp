#pragma once
#include "plots.hpp"
#include <QDockWidget>
#include <QFutureWatcher>
#include <QTimer>

class QComboBox;
class QSpinBox;
class QLabel;

class AnalysisWindow final : public QDockWidget {
  public:
    explicit AnalysisWindow(View, QWidget* parent = nullptr);
    ~AnalysisWindow() override;
    void refresh(const Project&, std::shared_ptr<Results>, std::uint64_t revision);
    PlotWidget* plot() const { return plot_; }

  private:
    void request();
    void start();
    void populate(const Project&);
    PlotWidget* plot_;
    QLabel* status_;
    QComboBox *field_, *wave_, *reference_, *configuration_;
    QSpinBox *first_, *last_, *grid_;
    QTimer debounce_;
    QFutureWatcher<std::shared_ptr<Results>> watcher_;
    std::shared_ptr<std::atomic<bool>> cancelled_;
    Project project_;
    std::shared_ptr<Results> scene_;
    std::uint64_t revision_ = UINT64_MAX;
    bool pending_ = false, initialized_ = false;
};
