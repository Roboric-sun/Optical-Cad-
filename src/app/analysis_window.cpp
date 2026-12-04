#include "analysis_window.hpp"
#include "number_input.hpp"
#include <QComboBox>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QtConcurrent>

using namespace optics;

AnalysisWindow::AnalysisWindow(View view, QWidget* parent)
    : QDockWidget(viewName(view), parent), cancelled_(std::make_shared<std::atomic<bool>>(false)) {
    setAttribute(Qt::WA_DeleteOnClose);
    auto* panel = new QWidget;
    auto* layout = new QVBoxLayout(panel);
    auto* settings = new QGroupBox("Настройки анализа");
    settings->setCheckable(true);
    settings->setChecked(false);
    auto* controls = new QWidget;
    auto* groupLayout = new QVBoxLayout(settings);
    groupLayout->addWidget(controls);
    controls->hide();
    connect(settings, &QGroupBox::toggled, controls, &QWidget::setVisible);
    auto* form = new QFormLayout(controls);
    configuration_ = new QComboBox;
    form->addRow("Конфигурация", configuration_);
    field_ = new QComboBox;
    field_->setObjectName("independentField");
    wave_ = new QComboBox;
    wave_->setObjectName("independentWave");
    first_ = new QSpinBox;
    last_ = new QSpinBox;
    grid_ = new QSpinBox;
    grid_->setRange(3, 65);
    grid_->setSingleStep(2);
    reference_ = new QComboBox;
    reference_->addItems({"Центроид", "Главный луч"});
    form->addRow("Поле / приёмник", field_);
    form->addRow("Длина волны", wave_);
    form->addRow("Показывать начиная с поверхности", first_);
    form->addRow("Плоскость после поверхности (0 — изображение)", last_);
    form->addRow(view == View::Layout ? "Лучей на схеме" : "Сетка зрачка", grid_);
    form->addRow("Отсчёт пятна", reference_);
    first_->setVisible(view == View::Layout);
    form->labelForField(first_)->setVisible(view == View::Layout);
    const bool detector = view == View::Scene || view == View::Detector || view == View::DetectorProfile;
    for (QWidget* input : {static_cast<QWidget*>(wave_), static_cast<QWidget*>(last_), static_cast<QWidget*>(grid_)})
        input->setEnabled(!detector);
    reference_->setEnabled(view == View::Spot || view == View::RMS);
    auto* units = new QComboBox;
    units->addItems({"мкм", "мм"});
    units->setEnabled(view == View::Spot);
    form->addRow("Единицы пятна", units);
    auto* zoom = new DecimalSpinBox;
    zoom->setRange(.2, 8);
    zoom->setValue(1);
    zoom->setSingleStep(.1);
    form->addRow("Масштаб", zoom);
    auto* projection=new QComboBox;projection->setObjectName("independentProjection");projection->addItems({"ZY","ZX","XY"});
    form->addRow("Проекция схемы",projection);projection->setEnabled(view==View::Layout);
    auto* equal=new QCheckBox("Одинаковый масштаб геометрических осей");equal->setChecked(true);equal->setEnabled(view==View::Layout);form->addRow(equal);
    auto* marker=new QComboBox;marker->setObjectName("spotMarker");marker->addItems({"Точка","Крест","Квадрат"});
    form->addRow("Символ луча",marker);marker->setEnabled(view==View::Spot);
    auto* points = new DecimalSpinBox;
    points->setRange(.5, 10);
    points->setValue(2);
    form->addRow("Радиус точки, пикс.", points);
    auto* lines = new DecimalSpinBox;
    lines->setRange(.5, 6);
    lines->setValue(1.6);
    form->addRow("Толщина линии, пикс.", lines);
    layout->addWidget(settings);
    status_ = new QLabel;
    layout->addWidget(status_);
    plot_ = new PlotWidget(view);
    plot_->independent = true;
    layout->addWidget(plot_, 1);
    auto* coordinates=new QLabel;coordinates->setObjectName("cursorCoordinates");layout->addWidget(coordinates);
    setWidget(panel);
    connect(plot_,&PlotWidget::cursorPosition,coordinates,&QLabel::setText);
    connect(equal,&QCheckBox::toggled,this,[this](bool on){plot_->equalLayoutAxes=on;if(on)plot_->zoomX=plot_->zoomY=1;plot_->update();});
    connect(projection,&QComboBox::currentIndexChanged,this,[this](int i){plot_->layoutProjection=i;plot_->update();});
    connect(marker,&QComboBox::currentIndexChanged,this,[this](int i){plot_->markerShape=i;plot_->update();});
    connect(units, &QComboBox::currentIndexChanged, this, [this](int i) {
        plot_->spotInMillimeters = i != 0;
        plot_->update();
    });
    connect(zoom, &QDoubleSpinBox::valueChanged, plot_, &PlotWidget::setZoom);
    connect(plot_, &PlotWidget::viewChanged, zoom, [zoom](double value) {
        const QSignalBlocker blocker(zoom);
        zoom->setValue(value);
    });
    connect(points, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        plot_->markerRadius = value;
        plot_->update();
    });
    connect(lines, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        plot_->lineWidth = value;
        plot_->update();
    });
    for (auto* combo : {field_, wave_, reference_, configuration_})
        connect(combo, &QComboBox::currentIndexChanged, this, [this] { request(); });
    for (auto* spin : {first_, last_, grid_})
        connect(spin, &QSpinBox::valueChanged, this, [this] { request(); });
    debounce_.setSingleShot(true);
    debounce_.setInterval(120);
    connect(&debounce_, &QTimer::timeout, this, [this] { start(); });
    connect(&watcher_, &QFutureWatcher<std::shared_ptr<Results>>::finished, this, [this, units, view] {
        if (!cancelled_->load()) {
            const auto data = watcher_.result();
            const QSignalBlocker blocker(units);
            if (data->angularSpots) {
                if (units->count() == 2) units->addItem("угл. мин");
                units->setCurrentIndex(2);
            } else {
                if (units->count() == 3) units->removeItem(2);
                units->setCurrentIndex(plot_->spotInMillimeters ? 1 : 0);
            }
            units->setEnabled(view == View::Spot && !data->angularSpots);
            plot_->setData(data);
            status_->setText(data->error.isEmpty() ? data->geometryWarning : data->error);
        }
        if (pending_) debounce_.start();
    });
}

AnalysisWindow::~AnalysisWindow() {
    cancelled_->store(true);
}

void AnalysisWindow::populate(const Project& project) {
    auto& system = project.system;
    const QSignalBlocker fieldBlock(field_), waveBlock(wave_), firstBlock(first_), lastBlock(last_), gridBlock(grid_), configurationBlock(configuration_);
    const int oldField = field_->currentIndex(), oldWave = wave_->currentIndex();
    const int oldConfiguration = configuration_->currentIndex();
    configuration_->clear();
    configuration_->addItem("Основная система");
    for (const auto& configuration : project.configurations)
        configuration_->addItem(QString::fromStdString(configuration.name));
    configuration_->setCurrentIndex(std::clamp(oldConfiguration, 0, configuration_->count()-1));
    configuration_->setEnabled(!project.configurations.empty() && project.mode == 0);
    field_->clear();
    wave_->clear();
    if (project.mode) {
        for (const auto& object : project.scene.objects)
            if (object.kind == ObjectKind::Detector) field_->addItem(QString::fromStdString(object.name));
    } else {
        for (const auto& field : system.fields)
            field_->addItem(QString("(%1, %2) %3").arg(field.x).arg(field.y).arg(QString::fromUtf8(fieldUnit(system.fieldType))));
        wave_->addItem("Все");
        for (const auto& wave : system.wavelengths)
            wave_->addItem(QString("%1 мкм").arg(wave.um, 0, 'g', 8));
    }
    field_->setCurrentIndex(std::clamp(oldField, 0, std::max(0, field_->count()-1)));
    wave_->setCurrentIndex(std::clamp(oldWave, 0, std::max(0, wave_->count()-1)));
    first_->setRange(0, int(system.surfaces.size()));
    first_->setSpecialValueText("Начало схемы");
    last_->setRange(0, int(system.surfaces.size()));
    last_->setSpecialValueText("Изображение");
    if (!initialized_) grid_->setValue(system.pupilGrid);
    initialized_ = true;
}

void AnalysisWindow::refresh(const Project& project, std::shared_ptr<Results> results, std::uint64_t revision) {
    const bool sequential = plot_->view != View::Scene && plot_->view != View::Detector && plot_->view != View::DetectorProfile;
    if (bool(project.mode) == sequential) {
        cancelled_->store(true);
        debounce_.stop();
        pending_ = false;
        revision_ = UINT64_MAX;
        status_->setText("Окно обновится при возврате в его режим");
        return;
    }
    if (!sequential) {
        scene_ = std::move(results);
        if (revision_ == revision) {
            request();
            return;
        }
    } else if (revision_ == revision) {
        return;
    }
    revision_ = revision;
    project_ = project;
    populate(project_);
    request();
}

void AnalysisWindow::request() {
    if (!initialized_ || revision_ == UINT64_MAX) return;
    cancelled_->store(true);
    pending_ = true;
    debounce_.start();
}

void AnalysisWindow::start() {
    if (watcher_.isRunning()) return;
    pending_ = false;
    const int selectedField = std::max(0, field_->currentIndex());
    if (project_.mode) {
        if (!scene_) return;
        auto copy = std::make_shared<Results>(*scene_);
        copy->detector = selectedField;
        plot_->setData(copy);
        status_->clear();
        return;
    }
    const int configuration = configuration_->currentIndex()-1;
    const int selectedWave = wave_->currentIndex()-1;
    const int end = last_->value();
    const int first = first_->value();
    const bool chiefReference = reference_->currentIndex() == 1;
    const int grid = grid_->value() | 1;
    const View view = plot_->view;
    cancelled_ = std::make_shared<std::atomic<bool>>(false);
    status_->setText("Идёт расчёт…");
    watcher_.setFuture(QtConcurrent::run([project = project_, selectedField, selectedWave, end, first, configuration,
                                           chiefReference, grid, view, cancel = cancelled_]() mutable {
        try {
            if (configuration >= 0) project = configurationProject(project, size_t(configuration));
            auto& s = project.system;
            // Resolve before slicing. Field heights continue to refer to the original prescription.
            applySolves(s, project.catalog);
            for (auto& field : s.fields) field = angularField(s, project.catalog, field);
            s.fieldType = FieldType::Angle;
            s.solves.clear();
            if (selectedWave >= 0) {
                s.wavelengths = {s.wavelengths.at(size_t(selectedWave))};
                s.primary = 0;
            }
            if (view == View::PSF || view == View::MTF)
                project.workspace["polychromaticDiffraction"] = selectedWave < 0 && s.wavelengths.size() > 1;
            const bool partial = end > 0 && size_t(end) < s.surfaces.size();
            const bool spotView = view == View::Spot || view == View::RMS;
            if (partial && view != View::Layout && !spotView) {
                if (size_t(end) <= s.stop)
                    throw std::invalid_argument("Для этого анализа плоскость должна следовать за STOP");
                s.surfaces.resize(size_t(end));
                s.defocus = 0;
                s.imageTilt = {};
                s.virtualImage = false;
                s.afocalImageSpace = false;
                project.workspace.remove("zemaxImport");
            }
            s.pupilGrid = grid;
            std::shared_ptr<Results> result;
            if (partial && spotView) {
                result = std::make_shared<Results>();
                result->project = std::move(project);
                result->field = selectedField;
                const auto& model = result->project;
                const auto errors = model.system.validate(model.catalog);
                if (!errors.empty()) throw std::invalid_argument(errors.front());
                result->spots = fieldSpots(model.system, model.catalog, [&] { return cancel->load(); }, size_t(end-1));
            } else {
                result = sequentialAnalysis(std::move(project), selectedField, cancel);
            }
            result->layoutStart = first;
            result->layoutEnd = partial && view == View::Layout ? end : 0;
            result->layoutRays = grid;
            result->onlySelectedLayoutField = view == View::Layout;
            if (chiefReference && result->error.isEmpty() && !cancel->load()) {
                for (auto& spot : result->spots) {
                    if (spot.samples.empty() || !spot.chiefImage) continue;
                    spot.centroid = *spot.chiefImage;
                    double sum = 0, weight = 0;
                    spot.maxRadius = 0;
                    for (const auto& sample : spot.samples) {
                        const auto delta = sample.image - spot.centroid;
                        const double radius = std::hypot(delta.x, delta.y);
                        spot.maxRadius = std::max(spot.maxRadius, radius);
                        sum += sample.power * radius * radius;
                        weight += sample.power;
                    }
                    if (weight > 0) spot.rms = std::sqrt(sum/weight);
                }
            }
            return result;
        } catch (const std::exception& e) {
            auto result = std::make_shared<Results>();
            result->project = std::move(project);
            result->error = QString::fromUtf8(e.what());
            return result;
        }
    }));
}
