#include "window.hpp"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QJsonDocument>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>

size_t coatingGUIChecks(Window& window) {
    size_t count = 0;
    auto check = [&](bool condition, const char* name) {
        ++count;
        if (!condition) throw std::runtime_error(name);
    };
    auto click = [&](const char* name) {
        auto* button = window.findChild<QToolButton*>(name);
        check(button && button->isEnabled(), "Optical physics command on the ribbon");
        button->click();
    };
    window.setProject(Project{});
    QTimer::singleShot(0, &window, [] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto* add = dialog->findChild<QPushButton*>("addFilmLayerButton");
        auto* table = dialog->findChild<QTableWidget*>("filmLayerTable");
        auto* polarizer = dialog->findChild<QCheckBox*>("coatingPolarizerCheck");
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        if (!add || !table || !polarizer || !buttons) { dialog->reject(); return; }
        add->click();
        table->item(0, 1)->setText("105,5");
        table->item(0, 2)->setText("0.01");
        polarizer->setChecked(true);
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    click("filmCoatingButton");
    const auto coating = window.project().system.surfaces.front().coating;
    check(coating.layers.size() == 1 && coating.layers.front().thicknessNm == 105.5 && coating.polarizer,
          "Ribbon editor applies coating with comma, point and polarizer");
    const auto project = window.project();
    const auto serialized = serializeProject(project);
    check(QJsonDocument::fromJson(serialized).object()["version"].toInt() == 15,
          "New project fields have a version identifier");
    QTemporaryDir location;
    const auto path = location.filePath("coated.optcad");
    saveProject(path, project);
    check(serializeProject(loadProject(path)) == serialized, "Coating reopens in native project");

    bool calculated = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        const auto* table = dialog->findChild<QTableWidget*>("thermalFocusTable");
        calculated = table && table->rowCount() == 15 && table->item(0, 4)->text().toDouble() > 0 &&
            table->item(0, 3)->text() != table->item(12, 3)->text();
        dialog->reject();
    });
    click("thermalFocusButton");
    check(calculated, "Thermal focus opens and shows a spectrum of temperatures");
    check(serializeProject(window.project()) == serialized, "Thermal report preserves the prescription");

    auto* configurations = window.findChild<QAction*>("thermalConfigurationsAction");
    check(configurations, "Thermal configurations action exists");
    bool fitted = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto* states = dialog->findChild<QTableWidget*>("thermalStatesTable");
        auto* table = dialog->findChild<QTableWidget*>("thermalStudyResultTable");
        auto* fit = dialog->findChild<QPushButton*>("fitThermalCompensationButton");
        auto* motion = dialog->findChild<QLineEdit*>("thermalMotionEdit");
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        if (!states || !table || !fit || !motion || !buttons) { dialog->reject(); return; }
        states->item(0, 1)->setText("-10,5");
        states->item(0, 2)->setText("102,5");
        fit->click();
        fitted = table->rowCount() == 9 && std::abs(motion->text().toDouble()) > .01;
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    configurations->trigger();
    check(fitted && window.project().thermalStudy &&
              window.project().thermalStudy->states[0].environment.temperatureC == -10.5 &&
              window.project().thermalStudy->states[0].environment.pressureKPa == 102.5,
          "Desktop can fit and apply a scenario with localized inputs");
    const auto configured = serializeProject(window.project());
    check(QJsonDocument::fromJson(configured).object()["version"].toInt() == 16,
          "Temperature settings select the new project format");
    saveProject(path, window.project());
    check(serializeProject(loadProject(path)) == configured, "Temperatures and film reopen together");
    window.findChild<QAction*>("undoAction")->trigger();
    auto designOnly = [](const QByteArray& data) {
        auto object = QJsonDocument::fromJson(data).object();
        object.remove("workspace");
        return object;
    };
    check(designOnly(serializeProject(window.project())) == designOnly(serialized),
          "Undo removes thermal settings and restores the original prescription");
    window.findChild<QAction*>("redoAction")->trigger();
    check(designOnly(serializeProject(window.project())) == designOnly(configured),
          "Redo restores the fitted coefficient and scenarios");

    const auto agfPath = location.filePath("test catalog.agf");
    QFile agf(agfPath);
    check(agf.open(QIODevice::WriteOnly), "Catalog fixture can be written");
    agf.write("NM GUI_GLASS 1 0 1.5 60\nCD 2.25 0 0 0 0 0\n"
              "TD 2e-6 0 0 0 0 0 20\nED 8 0 2.5 0 0\nIT .4 .9 10\nIT .7 .9 10\n");
    agf.close();
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->selectFile(agfPath);
        dialog->findChild<QLineEdit*>("fileNameEdit")->setText(agfPath);
        QMetaObject::invokeMethod(dialog, "accept");
    });
    click("importCatalogButton");
    const auto& glass = window.project().catalog.get("GUI_GLASS");
    check(glass.data.origin.source == "test catalog.agf" && glass.data.thermal &&
          glass.data.transmission.size() == 2, "Desktop imports material properties from an AGF file");
    bool displayed = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        const auto* table = dialog->findChild<QTableWidget*>();
        if (table) {
            for (int r = 0; r < table->rowCount(); ++r) {
                if (table->item(r, 0)->text() != "GUI_GLASS") continue;
                displayed = table->item(r, 5)->text().contains("ТКЛР") && table->item(r, 6)->text().contains("0.7") &&
                    table->item(r, 7)->toolTip().startsWith("SHA-256 ");
            }
        }
        dialog->reject();
    });
    click("glassCatalogButton");
    check(displayed, "Catalog shows thermal data, wavelength range and raw file fingerprint");

    window.setProject(Project{});
    const auto preOptimization = serializeProject(window.project());
    auto* thermalGeometry = window.findChild<QAction*>("thermalGeometryAction");
    check(thermalGeometry, "Thermal geometry action is available");
    bool previewWorked = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto* run = dialog->findChild<QPushButton*>("runThermalGeometryButton");
        auto* details = dialog->findChild<QPlainTextEdit*>("thermalGeometryReport");
        auto* tolerance = dialog->findChild<QLineEdit*>("thermalEflToleranceEdit");
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        if (!run || !details || !tolerance || !buttons) { dialog->reject(); return; }
        tolerance->setText("0,5");
        auto* apply = buttons->button(QDialogButtonBox::Ok);
        run->click();
        previewWorked = QTest::qWaitFor([&] { return apply->isEnabled(); }, 5000) &&
            details->toPlainText().contains("RMS ошибки фокуса") &&
            details->toPlainText().contains("Нагрев") &&
            designOnly(serializeProject(window.project())) == designOnly(preOptimization);
        if (previewWorked) apply->click();
        else dialog->reject();
    });
    thermalGeometry->trigger();
    check(previewWorked && window.project().thermalStudy &&
          window.project().system.surfaces[0].radius != 50,
          "Background thermal search previews then applies geometry and compensation");
    window.findChild<QAction*>("undoAction")->trigger();
    check(designOnly(serializeProject(window.project())) == designOnly(preOptimization),
          "Undo restores the full prescription after thermal optimization");
    bool spotPreviewWorked = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        auto* objective = dialog->findChild<QComboBox*>("thermalGeometryObjective");
        auto* run = dialog->findChild<QPushButton*>("runThermalGeometryButton");
        auto* details = dialog->findChild<QPlainTextEdit*>("thermalGeometryReport");
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        auto* iterations = dialog->findChild<QSpinBox*>("thermalGeometryIterations");
        if (objective && run && details && buttons && iterations) {
            objective->setCurrentIndex(1);
            iterations->setValue(3);
            run->click();
            spotPreviewWorked = QTest::qWaitFor([&] { return buttons->button(QDialogButtonBox::Ok)->isEnabled(); }, 30000) &&
                details->toPlainText().contains("RMS пятна по полям") &&
                details->toPlainText().contains("Нагрев · поле 3");
        }
        dialog->reject();
    });
    thermalGeometry->trigger();
    check(spotPreviewWorked && designOnly(serializeProject(window.project())) == designOnly(preOptimization),
          "GUI previews polychromatic thermal spots without modifying the design");
    return count;
}
