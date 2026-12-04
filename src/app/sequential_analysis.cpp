#include "plots.hpp"
#include <atomic>
#include <QJsonArray>

using namespace optics;

std::shared_ptr<Results> sequentialAnalysis(Project project, int selectedField,
                                            std::shared_ptr<std::atomic<bool>> cancelled) {
    auto result = std::make_shared<Results>();
    result->project = std::move(project);
    result->field = selectedField;
    const Project& model = result->project;
    const int field = result->field;
    auto errors = model.system.validate(model.catalog);
    const auto warning = zemaxAnalysisWarning(model.workspace);
    result->geometryWarning = warning;
    for(size_t i=0;i<model.system.surfaces.size();++i) if(model.system.surfaces[i].thickness<=0) {
        if(!result->geometryWarning.isEmpty())result->geometryWarning+='\n';
        result->geometryWarning+=QString("Строка %1: Толщина до следующей поверхности = %2 мм. Расчёт по введённому значению.").arg(i+1).arg(model.system.surfaces[i].thickness,0,'g',12);
    }
    if(requiresFormalGeometry(model.system))result->geometryWarning.prepend("ФОРМАЛЬНОЕ РЕШЕНИЕ — физически недостоверная геометрия.\n");
    const bool angular = model.system.afocalImageSpace;
    const auto importWarnings = model.workspace["zemaxImport"].toObject()["warnings"].toArray();
    for (const auto& warning : importWarnings) {
        if (!result->geometryWarning.isEmpty()) result->geometryWarning += '\n';
        result->geometryWarning += warning.toString();
    }
    if (angular) {
        if (!result->geometryWarning.isEmpty()) result->geometryWarning += '\n';
        result->geometryWarning += "Афокальное пространство · анализ выходных углов в угловых минутах.";
    }
    if (model.system.virtualImage) {
        if (!result->geometryWarning.isEmpty()) result->geometryWarning += '\n';
        result->geometryWarning += "Виртуальное изображение · обратная проекция выходящих лучей показана пунктиром.";
    }
    if (!errors.empty())
        result->error = "Исправьте данные: " + QString::fromStdString(errors.front());
    else
        try {
            const auto stopped = [&] { return cancelled->load(); };
            result->angularSpots = angular;
            result->spots = angular ? fieldAngularSpots(model.system, model.catalog, stopped)
                                    : fieldSpots(model.system, model.catalog, stopped);
            if (cancelled->load())
                return result;
            auto f = model.system.fields.at(field);
            try {
                result->fan = rayFan(model.system, model.catalog, f);
            } catch (const std::exception& e) {
                result->fanError = QString::fromStdString(e.what());
            }
            try {
                result->wave = wavefront(model.system, model.catalog, f);
            } catch (const std::exception& e) {
                result->waveError = QString::fromStdString(e.what());
            }
            try {
                result->diffraction = model.workspace["polychromaticDiffraction"].toBool(false)
                                          ? polychromaticDiffraction(model.system, model.catalog, f)
                                          : diffraction(model.system, model.catalog, f);
            } catch (const std::exception& e) {
                result->diffractionError = QString::fromStdString(e.what());
            }
            if (!angular) {
                try {
                    result->curves[0] = longitudinalAberration(model.system, model.catalog);
                } catch (...) {
                }
                try {
                    result->curves[1] = fieldCurvature(model.system, model.catalog);
                } catch (...) {
                }
                try {
                    result->curves[2] = chromaticFocus(model.system, model.catalog);
                } catch (...) {
                }
                if (!result->spots[field].traceFailed() || (!warning.isEmpty() && std::isfinite(result->spots[field].rms))) result->curves[3] = geometricMTF(result->spots[field]);
            }
            QString focus;
            if (angular) {
                focus = "Афокальное пространство · EFL = ∞ (конечный фокус отсутствует)";
                try {
                    const auto m = angularScale(model.system, model.catalog, f).matrix;
                    focus += QString(" · Увеличение X %1×, Y %2×").arg(m[0], 0, 'g', 5).arg(m[3], 0, 'g', 5);
                } catch (const std::exception&) {}
            } else try {
                auto p = paraxial(model.system, model.catalog,
                                  model.system.wavelengths[model.system.primary].um);
                focus = QString("EFL %1 мм · %2 f/%3").arg(p.efl, 0, 'f', 3)
                    .arg(model.system.objectDistance > 0 ? "раб." : "")
                    .arg(model.system.objectDistance > 0 && p.workingFNumber == 0 ? QString("—")
                        : QString::number(model.system.objectDistance > 0 ? p.workingFNumber : p.fNumber, 'f', 2));
            } catch (...) {
                try {
                    focus =
                        differentialFirstOrder(model.system, model.catalog,
                                               model.system.wavelengths[model.system.primary].um)
                                .afocal
                            ? "Афокальная система · EFL = ∞ · первый порядок 4×4"
                            : "Локальная система · первый порядок 4×4";
                } catch (...) {
                    focus = "Параксиальный расчёт неприменим";
                }
            }
            const auto& spot = result->spots[field];
            if (model.system.virtualImage) focus += " · Виртуальное изображение";
            if (spot.launched && spot.samples.size() < spot.launched)
                focus += QString(" · Лучи %1/%2").arg(spot.samples.size()).arg(spot.launched);
            if (spot.traceFailed()) focus += !warning.isEmpty() && std::isfinite(spot.rms) ? " · Недостоверный RMS по дошедшим лучам" : " · Ошибка трассировки";
            else if (!std::isfinite(spot.rms)) focus += " · На изображении нет мощности";
            const auto clear = clearSemiDiameters(resolvedSystem(model.system, model.catalog));
            int trimmed = 0;
            for (size_t i = 0; i < clear.size(); ++i)
                if (model.system.surfaces[i].enabled && model.system.surfaces[i].clipSemiDiameter && clear[i] < model.system.surfaces[i].semiDiameter - 1e-8)
                    ++trimmed;
            if (trimmed) {
                if (!result->geometryWarning.isEmpty()) result->geometryWarning += '\n';
                result->geometryWarning += QString("Края поверхностей обрезаны: %1. Расчёт "
                                                  "продолжается; внешние лучи отсекаются.")
                                              .arg(trimmed);
                focus += " · Обрезка краёв: " + QString::number(trimmed);
            }
            if (!importWarnings.isEmpty()) focus += QString(" · Предупреждения ZMX: %1").arg(importWarnings.size());
            result->summary =
                QString("Режим: последовательный    %1    Полей: %2    Волн: %3   "
                        " RMS: %4 %5    Готово")
                    .arg(focus)
                    .arg(model.system.fields.size())
                    .arg(model.system.wavelengths.size())
                    .arg((!spot.traceFailed() || !warning.isEmpty()) && std::isfinite(spot.rms)
                             ? QString::number(spot.rms * (angular ? arcminutesPerRadian : 1000), 'f', 3)
                             : QStringLiteral("—"))
                    .arg(angular ? "угл. мин" : "мкм");
        } catch (const std::exception& e) {
            result->error = QString::fromStdString(e.what());
        }
    if(requiresFormalGeometry(model.system))result->summary.prepend("ФОРМАЛЬНОЕ РЕШЕНИЕ · ");
    if(model.workspace.contains("lastFocus"))result->summary+= " · " + model.workspace["lastFocus"].toString();
    if (!result->error.isEmpty())
        result->summary = result->error;
    return result;
}
