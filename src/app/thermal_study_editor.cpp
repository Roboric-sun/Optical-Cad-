#include "thermal_study_editor.hpp"
#include "number_input.hpp"
#include <QAbstractItemModel>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

using namespace optics;

namespace {
QString editValue(double value) { return QLocale::c().toString(value, 'g', QLocale::FloatingPointShortest); }
QString reportValue(double value) { return QString::number(value, 'g', 9); }

double thermalNumber(const QString& text, const QString& label) {
    bool ok = false;
    const auto value = uiNumber(text, &ok);
    if (!ok) throw std::invalid_argument(("Проверьте поле «" + label + "»").toStdString());
    return value;
}
}

bool editThermalStudy(QWidget* parent, const Project& project, std::optional<ThermalStudy>& result) {
    const auto initial = project.thermalStudy.value_or(ThermalStudy::demo());
    QDialog dialog(parent);
    dialog.setObjectName("thermalStudyDialog");
    dialog.setWindowTitle("Термоконфигурации и компенсация фокуса");
    auto* layout = new QVBoxLayout(&dialog);
    auto* hint = new QLabel("Сравнение ведётся с фокусом каждой длины волны при 20 °C и 101,325 кПа. "
                            "Положительное перемещение отодвигает экран при нагреве.");
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* states = new QTableWidget(0, 4);
    states->setObjectName("thermalStatesTable");
    states->setHorizontalHeaderLabels({"Конфигурация", "Температура, °C", "Давление, кПа", "Вес"});
    states->setSelectionBehavior(QAbstractItemView::SelectRows);
    states->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    states->setAlternatingRowColors(true);
    layout->addWidget(states);
    auto append = [&](const ThermalState& state) {
        const int row = states->rowCount();
        states->insertRow(row);
        const QStringList cells{QString::fromStdString(state.name), editValue(state.environment.temperatureC),
            editValue(state.environment.pressureKPa), editValue(state.weight)};
        for (int col = 0; col < cells.size(); ++col)
            states->setItem(row, col, new QTableWidgetItem(cells[col]));
    };
    for (const auto& state : initial.states) append(state);
    auto* editButtons = new QHBoxLayout;
    auto* add = new QPushButton("Добавить конфигурацию");
    auto* remove = new QPushButton("Удалить строку");
    editButtons->addWidget(add);
    editButtons->addWidget(remove);
    editButtons->addStretch();
    layout->addLayout(editButtons);
    QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
        if (states->rowCount() >= int(maximumThermalStates)) return;
        append({QString("Конфигурация %1").arg(states->rowCount() + 1).toStdString(), {}});
        states->setCurrentCell(states->rowCount() - 1, 0);
    });
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (states->currentRow() >= 0) states->removeRow(states->currentRow());
    });

    auto* form = new QFormLayout;
    layout->addLayout(form);
    auto* expansion = new QLineEdit(editValue(initial.airGapPpm));
    auto* motion = new QLineEdit(editValue(initial.sensorMotionUmPerK));
    motion->setObjectName("thermalMotionEdit");
    auto* lower = new QLineEdit(editValue(initial.minimumMotionUmPerK));
    lower->setObjectName("thermalLowerMotionEdit");
    auto* upper = new QLineEdit(editValue(initial.maximumMotionUmPerK));
    upper->setObjectName("thermalUpperMotionEdit");
    form->addRow("ТКЛР воздушных зазоров, ppm/K", expansion);
    form->addRow("Компенсация экрана, мкм/К", motion);
    form->addRow("Нижняя граница подбора, мкм/К", lower);
    form->addRow("Верхняя граница подбора, мкм/К", upper);

    auto* summary = new QLabel;
    summary->setObjectName("thermalStudySummary");
    summary->setWordWrap(true);
    layout->addWidget(summary);
    auto* table = new QTableWidget(0, 7);
    table->setObjectName("thermalStudyResultTable");
    table->setHorizontalHeaderLabels({"Конфигурация", "λ, мкм", "Опорный зазор, мкм", "До, мкм",
        "После, мкм", "Дрейф до, мкм", "Дрейф после, мкм"});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setAlternatingRowColors(true);
    layout->addWidget(table);
    auto clearResults = [&] {
        table->setRowCount(0);
        summary->clear();
    };
    QObject::connect(states, &QTableWidget::itemChanged, &dialog, clearResults);
    QObject::connect(states->model(), &QAbstractItemModel::rowsRemoved, &dialog, clearResults);
    for (auto* field : {expansion, motion, lower, upper})
        QObject::connect(field, &QLineEdit::textChanged, &dialog, clearResults);

    auto read = [&] {
        ThermalStudy study;
        for (int row = 0; row < states->rowCount(); ++row) {
            auto cell = [&](int col) { return states->item(row, col)->text().trimmed(); };
            study.states.push_back({cell(0).toStdString(),
                {thermalNumber(cell(1), "Температура"), thermalNumber(cell(2), "Давление")},
                thermalNumber(cell(3), "Вес")});
        }
        study.airGapPpm = thermalNumber(expansion->text(), "ТКЛР");
        study.sensorMotionUmPerK = thermalNumber(motion->text(), "Компенсация экрана");
        study.minimumMotionUmPerK = thermalNumber(lower->text(), "Нижняя граница");
        study.maximumMotionUmPerK = thermalNumber(upper->text(), "Верхняя граница");
        study.validate();
        return study;
    };
    auto calculate = [&](bool fit) {
        clearResults();
        try {
            const auto study = read();
            const auto report = thermalStudyReport(project.system, project.catalog, study, fit);
            if (fit) {
                const QSignalBlocker blocked(motion);
                motion->setText(editValue(report.afterMotionUmPerK));
            }
            summary->setText(QString("Компенсация %1 → %2 мкм/К. RMS дрейфа %3 → %4 мкм. "
                                     "Максимальный дрейф %5 → %6 мкм.%7")
                .arg(reportValue(report.beforeMotionUmPerK), reportValue(report.afterMotionUmPerK),
                     reportValue(report.beforeRmsUm), reportValue(report.afterRmsUm),
                     reportValue(report.beforeMaxUm), reportValue(report.afterMaxUm),
                     report.limited ? " Достигнута граница подбора." : ""));
            table->setRowCount(int(report.samples.size()));
            for (int row = 0; row < table->rowCount(); ++row) {
                const auto& sample = report.samples[size_t(row)];
                const QStringList cells{QString::fromStdString(study.states[sample.state].name),
                    reportValue(sample.wavelengthUm), reportValue(sample.referenceOffsetUm),
                    reportValue(sample.beforeOffsetUm), reportValue(sample.afterOffsetUm),
                    reportValue(sample.beforeOffsetUm - sample.referenceOffsetUm),
                    reportValue(sample.afterOffsetUm - sample.referenceOffsetUm)};
                for (int col = 0; col < cells.size(); ++col)
                    table->setItem(row, col, new QTableWidgetItem(cells[col]));
            }
        } catch (const std::exception& e) {
            summary->setText(QString::fromUtf8(e.what()));
        }
    };
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* compare = buttons->addButton("Сравнить", QDialogButtonBox::ActionRole);
    auto* fit = buttons->addButton("Подобрать компенсацию", QDialogButtonBox::ActionRole);
    fit->setObjectName("fitThermalCompensationButton");
    buttons->button(QDialogButtonBox::Ok)->setText("Сохранить в проект");
    buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
    layout->addWidget(buttons);
    QObject::connect(compare, &QPushButton::clicked, &dialog, [&] { calculate(false); });
    QObject::connect(fit, &QPushButton::clicked, &dialog, [&] { calculate(true); });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            result = read();
            dialog.accept();
        } catch (const std::exception& e) {
            summary->setText(QString::fromUtf8(e.what()));
        }
    });
    if (project.thermalStudy) {
        auto* reset = buttons->addButton("Убрать из проекта", QDialogButtonBox::DestructiveRole);
        QObject::connect(reset, &QPushButton::clicked, &dialog, [&] {
            result.reset();
            dialog.accept();
        });
    }
    calculate(false);
    dialog.resize(900, 610);
    return dialog.exec() == QDialog::Accepted;
}
