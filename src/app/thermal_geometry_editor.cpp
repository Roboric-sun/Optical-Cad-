#include "thermal_study_editor.hpp"
#include "number_input.hpp"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <atomic>

using namespace optics;

namespace {
QString decimal(double value) { return QLocale::c().toString(value, 'g', QLocale::FloatingPointShortest); }
QString formatted(double value) { return QString::number(value, 'g', 9); }
bool sameVariable(const OptimizationVariable& a, const OptimizationVariable& b) {
    return a.parameter == b.parameter && (a.parameter == VariableParameter::Defocus || a.surface == b.surface);
}
QString variableName(const OptimizationVariable& v, const SequentialSystem& system) {
    if (v.parameter == VariableParameter::Defocus) return "Дефокус";
    QString type = v.parameter == VariableParameter::Radius ? "Радиус" : "Толщина после поверхности";
    return QString("%1 · %2").arg(type).arg(v.surface < system.surfaces.size() ? v.surface + 1 : 0);
}
double readValue(const QString& text, const QString& label) {
    bool valid = false;
    const double value = uiNumber(text, &valid);
    if (!valid) throw std::invalid_argument(("Проверьте поле «" + label + "»").toStdString());
    return value;
}

QString summarize(const ThermalGeometryResult& r, const Project& before, const Project& after,
                  const ThermalGeometryPlan& plan) {
    QString report = QString("RMS ошибки фокуса %1 → %2 мкм\n"
                             "Максимальная ошибка %3 → %4 мкм\n"
                             "Опорное ЭФР %5 → %6 мм\n"
                             "Тепловое перемещение экрана %7 → %8 мкм/К\n")
        .arg(formatted(r.before.rmsFocusUm), formatted(r.after.rmsFocusUm), formatted(r.before.maxFocusUm),
             formatted(r.after.maxFocusUm), formatted(r.before.nominalEflMm), formatted(r.after.nominalEflMm),
             formatted(r.before.sensorMotionUmPerK), formatted(r.after.sensorMotionUmPerK));
    if (r.before.rmsSpotUm && r.after.rmsSpotUm)
        report.prepend(QString("RMS пятна по полям %1 → %2 мкм\n")
            .arg(formatted(*r.before.rmsSpotUm), formatted(*r.after.rmsSpotUm)));
    report += QString("%1 · оценок %2\n\nПеременные, мм\n")
        .arg(QString::fromStdString(r.search.termination)).arg(r.search.evaluations);
    for (const auto& variable : plan.variables)
        report += QString("%1   %2 → %3\n").arg(variableName(variable, before.system),
            formatted(variableValue(before.system, variable)), formatted(variableValue(after.system, variable)));
    const auto& states = after.thermalStudy->states;
    size_t previous = SIZE_MAX;
    for (const auto& sample : r.samples) {
        if (sample.state != previous) {
            const auto& state = states.at(sample.state);
            report += QString("\n%1 · %2 °C · %3 кПа · ЭФР %4 → %5 мм\n")
                .arg(QString::fromStdString(state.name), formatted(state.environment.temperatureC),
                    formatted(state.environment.pressureKPa), formatted(r.before.primaryEflByStateMm[sample.state]),
                    formatted(r.after.primaryEflByStateMm[sample.state]));
            previous = sample.state;
        }
        report += QString("  λ %1 мкм   фокус − экран %2 → %3 мкм\n")
            .arg(formatted(sample.wavelengthUm), formatted(sample.beforeFocusUm), formatted(sample.afterFocusUm));
    }
    if (!r.fieldSamples.empty()) report += "\nRMS пятна и доля прошедших лучей по полям\n";
    for (const auto& sample : r.fieldSamples)
        report += QString("%1 · поле %2   %3 → %4 мкм · %5 → %6 %\n")
            .arg(QString::fromStdString(states.at(sample.state).name)).arg(sample.field + 1)
            .arg(formatted(sample.beforeRmsUm), formatted(sample.afterRmsUm),
                formatted(100 * sample.beforeSurvival), formatted(100 * sample.afterSurvival));
    return report;
}

struct GeometryOutcome {
    std::optional<Project> project;
    QString report;
};
}

std::optional<Project> editThermalGeometry(QWidget* parent, const Project& project) {
    const auto study = project.thermalStudy.value_or(ThermalStudy::demo());
    const auto defaults = thermalGeometryPlan(project, study);
    const auto initial = resolvedSystem(project.system, project.catalog);
    QDialog dialog(parent);
    dialog.setObjectName("thermalGeometryDialog");
    dialog.setWindowTitle("Термооптимизация геометрии");
    auto* layout = new QVBoxLayout(&dialog);
    auto* hint = new QLabel(QString("Расчёт по %1 термоконфигурациям. Цель — уменьшить разность "
        "между параксиальным фокусом и экраном. Допуск ЭФР отсчитывается от исходного ЭФР на главной длине волны.")
        .arg(study.states.size()));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* form = new QFormLayout;
    auto* tolerance = new QLineEdit(decimal(defaults.eflToleranceMm));
    tolerance->setObjectName("thermalEflToleranceEdit");
    auto* iterations = new QSpinBox;
    iterations->setObjectName("thermalGeometryIterations");
    iterations->setRange(1, 100);
    iterations->setValue(int(defaults.iterations));
    auto* fit = new QCheckBox("Подбирать также тепловое перемещение экрана");
    fit->setChecked(defaults.fitSensorMotion);
    auto* objective = new QComboBox;
    objective->setObjectName("thermalGeometryObjective");
    objective->addItems({"Параксиальный фокус", "RMS пятна по полям"});
    auto* pupil = new QSpinBox;
    pupil->setRange(3, 65);
    pupil->setValue(defaults.pupilGrid);
    pupil->setEnabled(false);
    auto* survival = new QSpinBox;
    survival->setRange(0, 100);
    survival->setValue(int(100 * defaults.minimumSurvival));
    survival->setEnabled(false);
    form->addRow("Цель оптимизации", objective);
    form->addRow("Сетка зрачка", pupil);
    form->addRow("Минимум прошедших лучей, %", survival);
    form->addRow("Допуск ЭФР, мм", tolerance);
    form->addRow("Число итераций", iterations);
    form->addRow(fit);
    layout->addLayout(form);

    auto* variables = new QTableWidget(0, 5);
    variables->setObjectName("thermalGeometryVariablesTable");
    variables->setHorizontalHeaderLabels({"Переменная", "Исходное, мм", "Мин., мм", "Макс., мм", "Шаг, мм"});
    variables->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    variables->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    variables->setAlternatingRowColors(true);
    layout->addWidget(variables);
    std::vector<OptimizationVariable> bindings;
    const auto append = [&](OptimizationVariable variable) {
        const auto stored = std::find_if(defaults.variables.begin(), defaults.variables.end(),
            [&](const auto& v) { return sameVariable(v, variable); });
        const bool checked = stored != defaults.variables.end();
        if (checked) variable = *stored;
        const int row = variables->rowCount();
        variables->insertRow(row);
        bindings.push_back(variable);
        auto* name = new QTableWidgetItem(variableName(variable, initial));
        name->setFlags((name->flags() | Qt::ItemIsUserCheckable) & ~Qt::ItemIsEditable);
        name->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
        variables->setItem(row, 0, name);
        auto* current = new QTableWidgetItem(decimal(variableValue(initial, variable)));
        current->setFlags(current->flags() & ~Qt::ItemIsEditable);
        variables->setItem(row, 1, current);
        for (int i = 0; i < 3; ++i) {
            const std::array values{variable.lower, variable.upper, variable.step};
            variables->setItem(row, i + 2, new QTableWidgetItem(decimal(values[size_t(i)])));
        }
    };
    for (size_t i = 0; i < initial.surfaces.size(); ++i) {
        const auto& surface = initial.surfaces[i];
        if (surface.kind == SurfaceKind::Refract && surface.radius != 0 &&
            !isSolved(project.system, SolveParameter::Radius, i))
            append({VariableParameter::Radius, i, std::min(.7 * surface.radius, 1.3 * surface.radius),
                std::max(.7 * surface.radius, 1.3 * surface.radius), .05 * std::abs(surface.radius)});
        if (!isSolved(project.system, SolveParameter::Thickness, i)) {
            const double margin = std::max(.1, .2 * surface.thickness);
            append({VariableParameter::Thickness, i, std::max(0., surface.thickness - margin),
                surface.thickness + margin, .2 * margin});
        }
    }
    append({VariableParameter::Defocus, 0, initial.defocus - 10, initial.defocus + 10, .5});

    auto* details = new QPlainTextEdit;
    details->setObjectName("thermalGeometryReport");
    details->setReadOnly(true);
    layout->addWidget(details);
    auto* progress = new QProgressBar;
    progress->hide();
    layout->addWidget(progress);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* run = buttons->addButton("Оптимизировать", QDialogButtonBox::ActionRole);
    run->setObjectName("runThermalGeometryButton");
    auto* apply = buttons->button(QDialogButtonBox::Ok);
    apply->setText("Применить результат");
    apply->setEnabled(false);
    buttons->button(QDialogButtonBox::Cancel)->setText("Закрыть");
    layout->addWidget(buttons);

    QFutureWatcher<GeometryOutcome> watcher;
    QTimer timer;
    std::optional<Project> candidate;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    auto done = std::make_shared<std::atomic<size_t>>(0);
    auto total = std::make_shared<std::atomic<size_t>>(1);
    auto invalidate = [&] {
        candidate.reset();
        apply->setEnabled(false);
        details->clear();
    };
    QObject::connect(variables, &QTableWidget::itemChanged, &dialog, invalidate);
    QObject::connect(tolerance, &QLineEdit::textChanged, &dialog, invalidate);
    QObject::connect(iterations, &QSpinBox::valueChanged, &dialog, invalidate);
    QObject::connect(fit, &QCheckBox::toggled, &dialog, invalidate);
    QObject::connect(objective, &QComboBox::currentIndexChanged, &dialog, [&](int index) {
        pupil->setEnabled(index == 1);
        survival->setEnabled(index == 1);
        invalidate();
    });
    QObject::connect(pupil, &QSpinBox::valueChanged, &dialog, invalidate);
    QObject::connect(survival, &QSpinBox::valueChanged, &dialog, invalidate);
    QObject::connect(&timer, &QTimer::timeout, &dialog, [&] {
        progress->setRange(0, int(total->load()));
        progress->setValue(int(done->load()));
    });
    QObject::connect(&watcher, &QFutureWatcher<GeometryOutcome>::finished, &dialog, [&] {
        timer.stop();
        progress->hide();
        variables->setEnabled(true);
        tolerance->setEnabled(true);
        iterations->setEnabled(true);
        fit->setEnabled(true);
        objective->setEnabled(true);
        pupil->setEnabled(objective->currentIndex() == 1);
        survival->setEnabled(objective->currentIndex() == 1);
        run->setEnabled(true);
        buttons->button(QDialogButtonBox::Cancel)->setText("Закрыть");
        auto outcome = watcher.result();
        candidate = std::move(outcome.project);
        details->setPlainText(outcome.report);
        apply->setEnabled(candidate.has_value());
    });
    QObject::connect(run, &QPushButton::clicked, &dialog, [&] {
        invalidate();
        try {
            ThermalGeometryPlan plan;
            plan.iterations = size_t(iterations->value());
            plan.eflToleranceMm = readValue(tolerance->text(), "Допуск ЭФР");
            plan.fitSensorMotion = fit->isChecked();
            plan.objective = objective->currentIndex() == 1 ? ThermalGeometryObjective::SpotRms
                                                           : ThermalGeometryObjective::ParaxialFocus;
            plan.pupilGrid = pupil->value();
            plan.minimumSurvival = survival->value() / 100.;
            for (int row = 0; row < variables->rowCount(); ++row) {
                if (variables->item(row, 0)->checkState() != Qt::Checked) continue;
                auto variable = bindings[size_t(row)];
                variable.lower = readValue(variables->item(row, 2)->text(), "Мин.");
                variable.upper = readValue(variables->item(row, 3)->text(), "Макс.");
                variable.step = readValue(variables->item(row, 4)->text(), "Шаг");
                plan.variables.push_back(variable);
            }
            variables->setEnabled(false);
            tolerance->setEnabled(false);
            iterations->setEnabled(false);
            fit->setEnabled(false);
            objective->setEnabled(false);
            pupil->setEnabled(false);
            survival->setEnabled(false);
            run->setEnabled(false);
            cancel->store(false);
            progress->setRange(0, 0);
            progress->show();
            buttons->button(QDialogButtonBox::Cancel)->setText("Остановить");
            details->setPlainText("Выполняется термооптимизация…");
            timer.start(60);
            watcher.setFuture(QtConcurrent::run([project, study, plan, cancel, done, total] {
                try {
                    auto trial = project;
                    trial.thermalStudy = study;
                    const auto report = optimizeThermalGeometry(trial.system, trial.catalog, *trial.thermalStudy,
                        plan, [&](size_t current, size_t maximum, double) {
                            done->store(current);
                            total->store(maximum);
                            return !cancel->load();
                        });
                    if (report.search.cancelled || cancel->load())
                        return GeometryOutcome{{}, "Расчёт остановлен."};
                    validateProject(trial);
                    auto text = summarize(report, project, trial, plan);
                    return GeometryOutcome{std::move(trial), text};
                } catch (const std::exception& e) {
                    return GeometryOutcome{{}, QString::fromUtf8(e.what())};
                }
            }));
        } catch (const std::exception& e) {
            details->setPlainText(QString::fromUtf8(e.what()));
        }
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, [&] {
        if (watcher.isRunning()) cancel->store(true);
        else dialog.reject();
    });
    dialog.resize(920, 670);
    const bool accepted = dialog.exec() == QDialog::Accepted;
    cancel->store(true);
    watcher.waitForFinished();
    if (accepted) return candidate;
    return {};
}
