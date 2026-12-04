#include "automation.hpp"
#include "optics/thermal.hpp"
#include <QJsonArray>
#include <QJsonDocument>
using namespace optics;
namespace {
QJsonArray values(const std::vector<double>& v) { QJsonArray out; for(double x:v) out.append(x); return out; }
QJsonArray vector(Vec3 p) {return {p.x,p.y,p.z};}
QJsonObject angularScaleJson(const AngularScale& scale) {
    const auto& m = scale.matrix;
    return {{"chief_arcmin", QJsonArray{scale.chiefRadians.x * arcminutesPerRadian,
                                        scale.chiefRadians.y * arcminutesPerRadian}},
            {"matrix", QJsonArray{QJsonArray{m[0], m[1]}, QJsonArray{m[2], m[3]}}}};
}
int option(const QJsonObject& o,const char* name,int fallback,int minimum,int maximum) {
    if(!o.contains(name)) return fallback;
    const auto v=o[name];
    if(!v.isDouble() || v.toDouble()<minimum || v.toDouble()>maximum || std::floor(v.toDouble())!=v.toDouble())
        throw std::invalid_argument(std::string("Invalid integer option: ")+name);
    return v.toInt();
}
double finiteNumber(const QJsonValue& v, const char* name) {
    if (!v.isDouble() || !std::isfinite(v.toDouble()))
        throw std::invalid_argument(std::string("Invalid numeric option: ") + name);
    return v.toDouble();
}
QJsonObject thermalStudyJson(const ThermalStudy& study, const ThermalStudyReport& report) {
    QJsonArray samples;
    for (const auto& sample : report.samples) {
        const auto& state = study.states.at(sample.state);
        samples.append(QJsonObject{{"state", double(sample.state)}, {"name", QString::fromStdString(state.name)},
            {"temperature_c", state.environment.temperatureC}, {"pressure_kpa", state.environment.pressureKPa},
            {"wavelength_um", sample.wavelengthUm}, {"reference_offset_um", sample.referenceOffsetUm},
            {"before_offset_um", sample.beforeOffsetUm}, {"after_offset_um", sample.afterOffsetUm},
            {"before_drift_um", sample.beforeOffsetUm - sample.referenceOffsetUm},
            {"after_drift_um", sample.afterOffsetUm - sample.referenceOffsetUm}});
    }
    return {{"before_motion_um_per_k", report.beforeMotionUmPerK}, {"after_motion_um_per_k", report.afterMotionUmPerK},
        {"before_rms_um", report.beforeRmsUm}, {"after_rms_um", report.afterRmsUm},
        {"before_max_um", report.beforeMaxUm}, {"after_max_um", report.afterMaxUm},
        {"limited", report.limited}, {"samples", samples}};
}
QJsonObject optimizeThermalRequest(Project& project, const QJsonObject& options) {
    if (options.contains("configuration"))
        throw std::invalid_argument("Термооптимизация меняет общую номинальную схему");
    auto study = project.thermalStudy.value_or(ThermalStudy::demo());
    auto plan = thermalGeometryPlan(project, study);
    if (options.contains("efl_tolerance_mm"))
        plan.eflToleranceMm = finiteNumber(options["efl_tolerance_mm"], "efl_tolerance_mm");
    plan.iterations = option(options, "iterations", int(plan.iterations), 1, 100);
    if (options.contains("objective")) {
        const auto objective = options["objective"].toString();
        if (objective == "spot_rms") plan.objective = ThermalGeometryObjective::SpotRms;
        else if (objective != "paraxial_focus") throw std::invalid_argument("Unknown thermal objective");
    }
    plan.pupilGrid = option(options, "pupil_grid", plan.pupilGrid, 3, 65);
    if (options.contains("minimum_survival"))
        plan.minimumSurvival = finiteNumber(options["minimum_survival"], "minimum_survival");
    for (const char* flag : {"fit_sensor_motion", "apply"})
        if (options.contains(flag) && !options[flag].isBool())
            throw std::invalid_argument(std::string("Invalid boolean option: ") + flag);
    plan.fitSensorMotion = options["fit_sensor_motion"].toBool(true);
    if (options.contains("variables")) {
        const auto array = options["variables"].toArray();
        if (!options["variables"].isArray() || array.isEmpty() || array.size() > 64)
            throw std::invalid_argument("Expected 1–64 thermal variables");
        plan.variables.clear();
        for (const auto& entry : array) {
            const auto v = entry.toObject();
            const auto type = v["parameter"].toString();
            VariableParameter parameter;
            if (type == "radius") parameter = VariableParameter::Radius;
            else if (type == "thickness") parameter = VariableParameter::Thickness;
            else if (type == "defocus") parameter = VariableParameter::Defocus;
            else throw std::invalid_argument("Unknown thermal variable parameter");
            if (parameter != VariableParameter::Defocus && !v.contains("surface"))
                throw std::invalid_argument("Radius and thickness require a surface index");
            const size_t surface = option(v, "surface", 0, 0, int(project.system.surfaces.size()) - 1);
            plan.variables.push_back({parameter, surface, finiteNumber(v["lower"], "lower"),
                finiteNumber(v["upper"], "upper"), finiteNumber(v["step"], "step")});
        }
    }
    std::vector<double> initial;
    for (const auto& variable : plan.variables) initial.push_back(variableValue(project.system, variable));
    const auto report = optimizeThermalGeometry(project.system, project.catalog, study, plan);
    project.thermalStudy = study;
    validateProject(project);
    const auto metrics = [](const ThermalGeometryMetrics& m) {
        QJsonObject result{{"nominal_efl_mm", m.nominalEflMm}, {"rms_focus_um", m.rmsFocusUm},
            {"max_focus_um", m.maxFocusUm}, {"sensor_motion_um_per_k", m.sensorMotionUmPerK},
            {"primary_efl_by_state_mm", values(m.primaryEflByStateMm)}};
        if (m.rmsSpotUm) result["rms_spot_um"] = *m.rmsSpotUm;
        return result;
    };
    QJsonArray rows, parameters;
    for (const auto& sample : report.samples) {
        const auto& state = study.states.at(sample.state);
        rows.append(QJsonObject{{"state", double(sample.state)}, {"name", QString::fromStdString(state.name)},
            {"temperature_c", state.environment.temperatureC}, {"pressure_kpa", state.environment.pressureKPa},
            {"wavelength_um", sample.wavelengthUm}, {"before_focus_um", sample.beforeFocusUm},
            {"after_focus_um", sample.afterFocusUm}});
    }
    for (size_t i = 0; i < plan.variables.size(); ++i) {
        const auto& v = plan.variables[i];
        const char* name = v.parameter == VariableParameter::Radius ? "radius" :
                           v.parameter == VariableParameter::Thickness ? "thickness" : "defocus";
        parameters.append(QJsonObject{{"parameter", name}, {"surface", double(v.surface)},
            {"before_mm", initial[i]}, {"after_mm", variableValue(project.system, v)}});
    }
    QJsonObject result{{"before", metrics(report.before)}, {"after", metrics(report.after)},
        {"efl_tolerance_mm", plan.eflToleranceMm}, {"samples", rows}, {"variables", parameters},
        {"evaluations", double(report.search.evaluations)}, {"history_um", values(report.search.history)},
        {"termination", QString::fromStdString(report.search.termination)}};
    if (plan.objective == ThermalGeometryObjective::SpotRms) {
        QJsonArray fields;
        for (const auto& f : report.fieldSamples) {
            const auto& state = study.states.at(f.state);
            fields.append(QJsonObject{{"state", double(f.state)}, {"field", double(f.field)},
                {"name", QString::fromStdString(state.name)}, {"temperature_c", state.environment.temperatureC},
                {"pressure_kpa", state.environment.pressureKPa}, {"before_rms_spot_um", f.beforeRmsUm},
                {"after_rms_spot_um", f.afterRmsUm}, {"before_survival", f.beforeSurvival},
                {"after_survival", f.afterSurvival}});
        }
        result["objective"] = "spot_rms";
        result["fields"] = fields;
    }
    if (options["apply"].toBool(true))
        result["project"] = QJsonDocument::fromJson(serializeProject(project)).object();
    return result;
}
}
static QJsonObject calculateRequest(const QJsonObject& request) {
    const auto operation=request["operation"].toString();
    if(operation=="import_zemax") {
        if(!request["data"].isString()) throw std::invalid_argument("import_zemax requires ZMX text in data");
        auto project=importZemax(request["data"].toString().toUtf8());
        return {{"project",QJsonDocument::fromJson(serializeProject(project)).object()}};
    }
    if(operation=="import_geopter") {
        auto project=importGeopter(QJsonDocument(request["data"].toObject()).toJson());
        return {{"project",QJsonDocument::fromJson(serializeProject(project)).object()}};
    }
    if(!request["project"].isObject()) throw std::invalid_argument("Request requires a project object");
    auto project=deserializeProject(QJsonDocument(request["project"].toObject()).toJson());
    const auto options=request["options"].toObject();
    if (operation == "import_agf") {
        if (!options["catalog_base64"].isString() || !options["source"].isString())
            throw std::invalid_argument("AGF import requires catalog_base64 and source");
        const auto decoded = QByteArray::fromBase64Encoding(options["catalog_base64"].toString().toLatin1(),
            QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded) throw std::invalid_argument("Invalid catalog_base64");
        const auto imported = importCatalogData(project, decoded.decoded, options["source"].toString());
        return {{"project", QJsonDocument::fromJson(serializeProject(imported)).object()}};
    }
    if(auto study=executeStudyRequest(project,operation,options))return *study;
    if (operation == "optimize_thermal_geometry") {
        return optimizeThermalRequest(project, options);
    }
    std::optional<size_t> configuration;
    if (options.contains("configuration"))
        configuration = option(options, "configuration", 0, 0, int(project.configurations.size()) - 1);
    if (operation == "thermal_study" || operation == "fit_thermal_compensation") {
        const auto study = project.thermalStudy.value_or(ThermalStudy::demo());
        const bool fit = operation == "fit_thermal_compensation";
        const auto model = configuration ? configurationProject(project, *configuration) : project;
        const auto report = thermalStudyReport(model.system, model.catalog, study, fit);
        auto result = thermalStudyJson(study, report);
        if (fit) {
            project.thermalStudy = study;
            project.thermalStudy->sensorMotionUmPerK = report.afterMotionUmPerK;
            result["project"] = QJsonDocument::fromJson(serializeProject(project)).object();
        }
        return result;
    }
    if (configuration) project = configurationProject(project, *configuration);
    auto& s=project.system;auto& c=project.catalog;
    QJsonObject result;
    if(operation=="validate") result["valid"]=true;
    else if (operation == "material_transmission") {
        if (!options["material"].isString()) throw std::invalid_argument("Expected a material name");
        const auto& material = c.get(options["material"].toString().toStdString());
        const double wave = finiteNumber(options["wavelength_um"], "wavelength_um");
        const double length = finiteNumber(options["length_mm"], "length_mm");
        if (length < 0) throw std::invalid_argument("Path length must be nonnegative");
        material.index(wave);
        const double alpha = material.absorptionPerMm(wave);
        result = {{"transmission", length == 0 ? 1 : std::exp(-alpha * length)},
                  {"absorption_per_mm", std::isfinite(alpha) ? QJsonValue(alpha) : QJsonValue()},
                  {"has_table", !material.data.transmission.empty()}};
    }
    else if (operation == "film_response") {
        const bool scene = options["scene"].toBool(false);
        if ((options.contains("scene") && !options["scene"].isBool()) ||
            (options.contains("reverse") && !options["reverse"].isBool()))
            throw std::invalid_argument("scene and reverse must be boolean");
        const size_t count = scene ? project.scene.objects.size() : s.surfaces.size();
        const int element = option(options, "element", 0, 0, int(count) - 1);
        const auto& coating = scene ? project.scene.objects.at(element).coating : s.surfaces.at(element).coating;
        const double degree = finiteNumber(options["angle_degrees"], "angle_degrees");
        if (degree < 0 || degree > 90) throw std::invalid_argument("Angle must be 0–90 degrees");
        const double wave = finiteNumber(options["wavelength_um"], "wavelength_um");
        if (wave < .2 || wave > 5) throw std::invalid_argument("Wavelength must be 0.2–5 µm");
        const auto film = coatingResponse(coating, c, finiteNumber(options["incident_index"], "incident_index"),
            finiteNumber(options["exit_index"], "exit_index"), std::cos(degree * deg), wave,
            options["reverse"].toBool(false));
        auto spectrum = [](std::complex<double> r, std::complex<double> t) {
            return QJsonObject{{"r", std::norm(r)}, {"t", std::norm(t)},
                {"a", std::max(0., 1 - std::norm(r) - std::norm(t))},
                {"jones_r", QJsonArray{r.real(), r.imag()}}, {"jones_t", QJsonArray{t.real(), t.imag()}}};
        };
        result = {{"s", spectrum(film.reflected.s, film.transmitted.s)},
                  {"p", spectrum(film.reflected.p, film.transmitted.p)}};
    } else if (operation == "thermal_focus") {
        const auto input = options["temperatures_c"].toArray();
        if (input.isEmpty() || input.size() > 51) throw std::invalid_argument("Expected 1–51 temperatures");
        std::vector<double> temperatures;
        for (const auto& temperature : input)
            temperatures.push_back(finiteNumber(temperature, "temperatures_c"));
        const auto samples = thermalFocus(s, c, temperatures,
            options.contains("pressure_kpa") ? finiteNumber(options["pressure_kpa"], "pressure_kpa") : thermalReferenceKPa,
            options.contains("air_gap_ppm_k") ? finiteNumber(options["air_gap_ppm_k"], "air_gap_ppm_k") : 0);
        QJsonArray rows;
        for (const auto& a : samples) {
            QJsonArray glasses;
            for (const auto& glass : a.glassIndices)
                glasses.append(QJsonObject{{"material", QString::fromStdString(glass.material)},
                    {"absolute", glass.absolute}, {"relative", glass.relative}});
            rows.append(QJsonObject{{"temperature_c", a.temperatureC}, {"wavelength_um", a.wavelengthUm},
                {"air_index", a.airIndex}, {"efl_mm", a.eflMm}, {"bfl_mm", a.bflMm},
                {"image_offset_mm", a.imageOffsetMm}, {"glass_indices", glasses}});
        }
        result = {{"samples", rows}};
    } else if(operation=="autofocus") {
        if(options.contains("all_fields") && !options["all_fields"].isBool())throw std::invalid_argument("all_fields must be boolean");
        result["image_z_mm"]=options["all_fields"].toBool() ?
            autofocusAllFields(s,c,option(options,"pupil_grid",s.pupilGrid,3,65)) : autofocus(s,c);
    }
    else if (operation == "angular_scale") {
        const auto field = option(options, "field", 0, 0, int(s.fields.size()) - 1);
        result = angularScaleJson(angularScale(s, c, s.fields[field]));
    } else if(operation=="first_order") {
        const double wavelength=options.contains("wavelength") ? options["wavelength"].toDouble(-1) : s.wavelengths[s.primary].um;
        const double step=options.contains("step") ? options["step"].toDouble(-1) : 1e-5;
        const auto d=differentialFirstOrder(s,c,wavelength,step);
        QJsonArray matrix;for(size_t row=0;row<4;++row)matrix.append(QJsonArray{d.matrix[4*row],d.matrix[4*row+1],d.matrix[4*row+2],d.matrix[4*row+3]});
        result={{"matrix",matrix},{"afocal",d.afocal},{"output_index",d.outputIndex},
            {"chief_image_local_mm",vector(d.chiefImage)},{"chief_direction_local",vector(d.chiefDirection)}};
    }
    else if(operation=="optimize") {
        auto plan=project.optimization.value_or(defaultOptimization(s,c));
        const auto optimized=optimize(s,c,plan);
        result={{"before",optimized.before},{"after",optimized.after},{"evaluations",double(optimized.evaluations)},
                {"history",values(optimized.history)},{"termination",QString::fromStdString(optimized.termination)},
                {"algorithm",int(plan.algorithm)}};
        QJsonArray starts;
        for(const auto& run:optimized.starts)starts.append(QJsonObject{{"valid",run.valid},{"before",run.before},
            {"after",run.after},{"evaluations",double(run.evaluations)}});
        result["starts"]=starts;
    } else if(operation=="analyze") {
        const int grid=option(options,"pupil_grid",s.pupilGrid,3,65);
        if (s.afocalImageSpace) {
            result["image_projection"] = "afocal";
        } else try {
            const auto para=paraxial(s,c,s.wavelengths[s.primary].um);
            result={{"efl_mm",para.efl},{"bfl_mm",para.bfl},{"f_number",para.fNumber},{"working_f_number",para.workingFNumber},{"image_z_mm",s.imageZ(c)}};
        }catch(const std::exception& e){result["paraxial_error"]=QString::fromUtf8(e.what());}
        const QJsonValue importWarnings = project.workspace["zemaxImport"].toObject().value("warnings");
        if (importWarnings.isArray() && !importWarnings.toArray().isEmpty()) result["import_warnings"] = importWarnings;
        if (s.virtualImage) {
            result["image_projection"] = "virtual";
            result["analysis_warning"] = "Zemax: виртуальная плоскость, доступна геометрическая проекция.";
        }
        const auto frames=sequentialFrames(s,c);result["image_origin_world_mm"]=vector(frames.image.position-globalCoordinateOrigin(project));
        if (s.afocalImageSpace) result["image_z_mm"] = frames.image.position.z;
        result["spot_coordinates"] = s.afocalImageSpace ? "output angles" :
                                     s.imageTilt.norm2() != 0 ? "projected image XY" :
                                     hasCoordinates(s) ? "local image plane" : "world XY";
        QJsonObject indices;
        for(const auto& surface:s.surfaces) indices[QString::fromStdString(surface.material)]=c.get(surface.material).index(s.wavelengths[s.primary].um);
        result["refractive_indices"]=indices;
        result["effective_semidiameters_mm"]=values(clearSemiDiameters(resolvedSystem(s,c)));
        QJsonArray fields;
        for(auto field:s.fields) {
            const auto sp = s.afocalImageSpace ? angularSpot(s, c, field, grid) : spot(s, c, field, grid);
            const char* rmsKey = s.afocalImageSpace ? "rms_arcmin" : "rms_mm";
            const char* centroidKey = s.afocalImageSpace ? "centroid_arcmin" : "centroid_mm";
            QJsonObject item{{"x",field.x},{"y",field.y},{"unit",s.fieldType==FieldType::Angle?"deg":"mm"},
                {"launched",double(sp.launched)},
                {"survived",double(sp.samples.size())},{"missed",double(sp.missed)},
                {"tir",double(sp.totalInternalReflection)},{"invalid_rays",double(sp.invalid)},
                {"chief_ray_failed",sp.chiefFailed}};
            const bool validSpot = !sp.traceFailed() && std::isfinite(sp.rms);
            item["spot_status"] = sp.traceFailed() ? "trace_failed" : validSpot ? "ok" : "no_power";
            const bool partial = sp.traceFailed() && std::isfinite(sp.rms) && !zemaxAnalysisWarning(project.workspace).isEmpty();
            if (partial) {
                item["spot_status"] = "partial";
                item["analysis_warning"] = "Недостоверный результат: RMS и центр рассчитаны только по дошедшим лучам.";
            }
            if (validSpot || partial) {
                const double scale = s.afocalImageSpace ? arcminutesPerRadian : 1;
                item[rmsKey] = sp.rms * scale;
                item[centroidKey] = s.afocalImageSpace
                    ? QJsonArray{sp.centroid.x * scale, sp.centroid.y * scale} : vector(sp.centroid);
                const auto energy = encircledEnergy(sp);
                auto radii = energy.x;
                for (auto& radius : radii) radius *= scale;
                item[s.afocalImageSpace ? "encircled_radius_arcmin" : "encircled_radius_mm"] = values(radii);
                item["encircled_fraction"] = values(energy.y[0]);
            } else {
                item[rmsKey] = QJsonValue::Null;
                item[centroidKey] = QJsonValue::Null;
            }
            try {const auto wf=wavefront(s,c,field,grid);item["opd_rms_mm"]=wf.rms;item["opd_pv_mm"]=wf.pv;}
            catch(const std::exception& e){item["wavefront_error"]=QString::fromUtf8(e.what());}
            if (s.afocalImageSpace) {
                try { item["angular_scale"] = angularScaleJson(angularScale(s, c, field)); }
                catch (const std::exception& e) { item["angular_scale_error"] = QString::fromUtf8(e.what()); }
            }
            fields.append(item);
        }
        result["fields"]=fields;
        if (s.afocalImageSpace) return result;
        try {const auto dist=distortion(s,c);result["distortion_percent"]=values(dist.y[0]);}catch(const std::exception& e){result["distortion_error"]=QString::fromUtf8(e.what());}
        try {const auto curve=fieldCurvature(s,c);result["tangential_focus_mm"]=values(curve.y[0]);result["sagittal_focus_mm"]=values(curve.y[1]);}catch(const std::exception& e){result["field_curvature_error"]=QString::fromUtf8(e.what());}
    } else if(operation=="diffraction") {
        const auto field=option(options,"field",0,0,int(s.fields.size())-1);
        const auto size=option(options,"size",64,32,128);
        const auto grid=option(options,"pupil_grid",size/2+1,9,65);
        const auto d=polychromaticDiffraction(s,c,s.fields[field],size,grid);
        result={{"size",d.size},{"psf",values(d.psf)},{"mtf_x",values(d.mtfX)},{"mtf_y",values(d.mtfY)}};
        if (d.pixelArcmin > 0) {
            result["pixel_arcmin"] = d.pixelArcmin;
            result["frequency_per_arcmin"] = values(d.frequency);
        } else {
            result["pixel_um"] = d.pixelUm;
            result["frequency_per_mm"] = values(d.frequency);
        }
    } else if(operation=="trace_rays") {
        const auto system=resolvedSystem(s,c);
        const auto localFrames=sequentialFrames(system);
        QJsonArray rays;
        std::vector<Vec3> pupils{{0,0,0},{0,.5,0},{0,1,0}};
        if(options.contains("pupil_grid")) {
            const int grid=option(options,"pupil_grid",9,3,65);pupils.clear();
            for(int y=0;y<grid;++y)for(int x=0;x<grid;++x) {
                Vec3 p{2.*x/(grid-1)-1,2.*y/(grid-1)-1,0};if(p.norm2()<=1+1e-12)pupils.push_back(p);
            }
        }
        if (options.contains("pupils")) {
            if (!options["pupils"].isArray()) throw std::invalid_argument("pupils must be an array");
            const auto list = options["pupils"].toArray();
            if (list.isEmpty() || list.size() > 15000) throw std::invalid_argument("Invalid pupil count");
            pupils.clear();
            for (const auto& value : list) {
                const auto point = value.toArray();
                if (point.size() != 2 || !point[0].isDouble() || !point[1].isDouble() ||
                    std::abs(point[0].toDouble()) > 2 || std::abs(point[1].toDouble()) > 2)
                    throw std::invalid_argument("Invalid pupil coordinate");
                pupils.push_back({point[0].toDouble(), point[1].toDouble(), 0});
            }
        }
        const size_t firstField=options.contains("field")?option(options,"field",0,0,int(system.fields.size())-1):0;
        const size_t lastField=options.contains("field")?firstField+1:system.fields.size();
        for(size_t fi=firstField;fi<lastField;++fi) for(auto pupil:pupils) {
            const auto launched=pupilRay(system,c,system.fields[fi],system.wavelengths[system.primary].um,pupil.x,pupil.y);
            const auto path=trace(system,c,launched,!system.afocalImageSpace,SIZE_MAX,options["respect_apertures"].toBool(false));
            QJsonArray points;
            for (size_t i = 1; i < path.points.size(); ++i) {
                const auto& frame = i <= path.surfaceIndices.size()
                    ? localFrames.surfaces[path.surfaceIndices[i-1]] : localFrames.image;
                const auto point = hasCoordinates(system) ? frame.local(path.points[i])
                    : path.points[i] - Vec3{0,0,frame.position.z};
                points.append(vector(point));
            }
            QJsonArray world;for(const auto& point:path.points)world.append(vector(point-globalCoordinateOrigin(project)));
            QJsonObject sample{{"points_world_mm",world},{"image_local_mm",vector(path.imageLocal)},{"field",double(fi)},{"pupil_x",pupil.x},{"pupil_y",pupil.y},{"complete",path.status==TraceStatus::Complete},
                {"points",points},{"status",int(path.status)},{"opl_mm",path.opl},{"origin_mm",vector(launched.origin-globalCoordinateOrigin(project))},
                {"direction",vector(launched.direction)},{"power",path.power},
                {"bulk_absorbed_power",path.bulkAbsorbedPower},
                {"exit_point_mm",vector(path.exitPoint-globalCoordinateOrigin(project))},{"exit_direction",vector(path.exitDirection)},
                {"image_mm",vector(path.image-globalCoordinateOrigin(project))},{"exit_index",path.index}};
            if(path.status!=TraceStatus::Complete){sample.remove("image_mm");sample.remove("image_local_mm");}
            if (path.exitPolarization)
                sample["exit_polarization"] = QJsonObject{{"axis", vector(path.exitPolarization->axis)},
                                                           {"stokes", vector(path.exitPolarization->stokes)}};
            if (path.backwardImageProjection) sample["backward_image_projection"] = true;
            if (system.afocalImageSpace) {
                sample.remove("image_mm");
                sample.remove("image_local_mm");
                sample["exit_direction_local"] = vector(localFrames.image.inverseRotate(path.exitDirection));
            } else if (system.imageTilt.norm2() != 0 && path.status == TraceStatus::Complete) {
                sample["image_reference_mm"] = vector(localFrames.imageReference.local(path.image));
            }
            rays.append(sample);
        }
        result["rays"]=rays;
    } else if(operation=="wavefront") {
        const auto field=option(options,"field",0,0,int(s.fields.size())-1);
        const auto grid=option(options,"pupil_grid",17,3,65);
        const auto wf=wavefront(s,c,s.fields[field],grid);
        QJsonArray samples;
        for(const auto& point:wf.samples) samples.append(QJsonObject{{"pupil_x",point.px},{"pupil_y",point.py},{"opd_mm",point.opd},{"power",point.power}});
        result={{"rms_mm",wf.rms},{"pv_mm",wf.pv},{"wavelength_um",wf.wavelength},{"samples",samples}};
    } else if(operation=="trace_scene") {
        const auto t=traceScene(project.scene,c);
        result={{"launched",double(t.launched)},{"launched_w",t.launchedPower},{"detected_w",t.detectedPower},
            {"absorbed_w",t.absorbedPower},{"bulk_absorbed_w",t.bulkAbsorbedPower},
            {"escaped_w",t.escapedPower},{"truncated_w",t.truncatedPower}};
        QJsonArray detectors;
        for(const auto& d:t.detectors) {
            const auto& object=project.scene.objects[d.objectIndex];
            const auto stats=detectorStatistics(d,object.size.x,object.size.y);
            detectors.append(QJsonObject{{"object",double(d.objectIndex)},{"nx",d.nx},{"ny",d.ny},
                {"watts",values(d.watts)},{"power_w",stats.power},{"rms_mm",stats.rmsRadius},
                {"has_power",stats.hasPower},{"centroid_mm",vector(stats.centroid)}});
        }
        result["detectors"]=detectors;
    } else if(operation=="export_geopter") result["data"]=QJsonDocument::fromJson(exportGeopter(project)).object();
    else throw std::invalid_argument("Unknown operation: "+operation.toStdString());
    if(operation=="autofocus"||operation=="optimize")
        result["project"]=QJsonDocument::fromJson(serializeProject(project)).object();
    if(requiresFormalGeometry(s)){result["formal_solution"]=true;result["physical_valid"]=false;result["analysis_warning"]="Формальное решение: физически недостоверная геометрия. " + result.value("analysis_warning").toString();}
    if(project.workspace.contains("globalOriginSurface")){
        const auto origin=globalCoordinateOrigin(project);result["reporting_origin_world_mm"]=vector(origin);
        if(result.value("image_z_mm").isDouble())result["image_z_mm"]=result.value("image_z_mm").toDouble()-origin.z;
    }
    return result;
}

QJsonObject executeRequest(const QJsonObject& request) {
    auto result = calculateRequest(request);
    const auto workspace = request.value("project").toObject().value("workspace").toObject();
    const auto warning = zemaxAnalysisWarning(workspace);
    if (!warning.isEmpty()) {
        result["experimental"] = true;
        result["analysis_warning"] = result.value("analysis_warning").toString()+warning;
        result["import_warnings"] = workspace.value("zemaxImport").toObject().value("warnings").toArray();
    }
    return result;
}
