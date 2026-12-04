#include "plot_scale.hpp"
#include "plots.hpp"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QToolBar>
#include <QWheelEvent>
#include <QToolTip>
#include <algorithm>

using namespace optics;
QByteArray detectorProfileCSV(const DetectorStatistics& s) {
    QByteArray csv = "axis,position_mm,integrated_power_W_per_mm\n";
    for (int axis = 0; axis < 2; ++axis) {
        const auto& coordinates = axis ? s.y : s.x;
        const auto& values = axis ? s.marginalY : s.marginalX;
        for (size_t i = 0; i < coordinates.size(); ++i)
            csv += QString("%1,%2,%3\n").arg(axis ? "Y" : "X")
                       .arg(coordinates[i], 0, 'g', 14).arg(values.at(i), 0, 'g', 14).toUtf8();
    }
    return csv;
}
QByteArray detectorStatisticsCSV(const DetectorData& d, const DetectorStatistics& s,
                                 double launchedPower, bool partial) {
    QByteArray csv = "metric,value,unit\n";
    auto row = [&](QString key, double value, QString unit, bool valid = true) {
        csv += QString("%1,%2,%3\n").arg(key, valid ? QString::number(value, 'g', 14) : QString(), unit).toUtf8();
    };
    row("partial_trace", partial ? 1 : 0, "boolean");
    row("has_power", s.hasPower ? 1 : 0, "boolean");
    row("hits", double(d.hits), "count");
    row("power", s.power, "W");
    row("launched_power", launchedPower, "W");
    row("efficiency", launchedPower > 0 ? s.power / launchedPower : 0, "fraction", launchedPower > 0);
    row("minimum_irradiance", s.minimum, "W/mm2");
    row("maximum_irradiance", s.maximum, "W/mm2");
    row("mean_irradiance", s.mean, "W/mm2");
    row("coefficient_of_variation", s.coefficientOfVariation, "fraction", s.hasPower);
    row("centroid_x", s.centroid.x, "mm", s.hasPower);
    row("centroid_y", s.centroid.y, "mm", s.hasPower);
    row("rms_x", s.rmsX, "mm", s.hasPower);
    row("rms_y", s.rmsY, "mm", s.hasPower);
    row("rms_radius", s.rmsRadius, "mm", s.hasPower);
    row("radius_50", s.radius50, "mm", s.hasPower);
    row("radius_80", s.radius80, "mm", s.hasPower);
    return csv;
}
QByteArray rayFanCSV(const RayFan& fan) {
    QByteArray csv = fan.angular
        ? "wavelength_um,pupil,tangential_arcmin,sagittal_arcmin,tangential_valid,sagittal_valid\n"
        : "wavelength_um,pupil,tangential_um,sagittal_um,tangential_valid,sagittal_valid\n";
    auto number = [](double value) {
        return std::isfinite(value) ? QString::number(value, 'g', 14) : QString();
    };
    for (size_t wave = 0; wave < fan.wavelengths.size(); ++wave)
        for (size_t i = 0; i < fan.tangential.x.size(); ++i) {
            double t = fan.tangential.y.at(wave).at(i), s = fan.sagittal.y.at(wave).at(i);
            csv += QString("%1,%2,%3,%4,%5,%6\n")
                       .arg(number(fan.wavelengths[wave]), number(fan.tangential.x[i]), number(t),
                            number(s))
                       .arg(std::isfinite(t) ? 1 : 0)
                       .arg(std::isfinite(s) ? 1 : 0)
                       .toUtf8();
        }
    return csv;
}
static const QColor colors[] = {QColor("#006bc6"), QColor("#268638"), QColor("#de2828"),
                                QColor("#9467bd"), QColor("#bdab2e")};
QString viewName(View v) {
    switch (v) {
    case View::Layout:
        return "Схема системы";
    case View::Spot:
        return "Точечная диаграмма";
    case View::Fan:
        return "Лучевые аберрации";
    case View::OPD:
        return "Разность хода";
    case View::Wavefront:
        return "Волновой фронт";
    case View::PSF:
        return "Функция рассеяния";
    case View::MTF:
        return "ЧКХ (MTF)";
    case View::RMS:
        return "RMS по полям";
    case View::Scene:
        return "3D-модель хода лучей";
    case View::Detector:
        return "Карта облучённости";
    case View::Longitudinal:
        return "Сферохроматизм";
    case View::FieldCurvature:
        return "Кривизна поля";
    case View::ChromaticFocus:
        return "Хроматический фокус";
    case View::GeometricMTF:
        return "Геометрическая MTF";
    case View::DetectorProfile:
        return "Профили и статистика детектора";
    }
    return {};
}
static QColor heat(double t) {
    t = std::clamp(t, 0., 1.);
    const QColor c[] = {QColor("#24234a"), QColor("#624682"), QColor("#be536d"), QColor("#f59b47"),
                        QColor("#fff6a2")};
    int i = std::min(3, int(t * 4));
    double f = t * 4 - i;
    return QColor::fromRgbF(c[i].redF() * (1 - f) + c[i + 1].redF() * f,
                            c[i].greenF() * (1 - f) + c[i + 1].greenF() * f,
                            c[i].blueF() * (1 - f) + c[i + 1].blueF() * f);
}
PlotWidget::PlotWidget(View v, QWidget* parent) : QWidget(parent), view(v) {
    setMinimumSize(280, 210);
    if (v == View::Fan)
        setMinimumSize(500, 250);
    if (v == View::DetectorProfile)
        setMinimumSize(650, 320);
    setMouseTracking(true);
    setObjectName("plot_" + QString::number(int(v)));
}
void PlotWidget::resizeEvent(QResizeEvent* event) {
    if (auto* bar = findChild<QToolBar*>("plotToolbar", Qt::FindDirectChildrenOnly))
        bar->setGeometry(0, 0, width(), 29);
    QWidget::resizeEvent(event);
}
void PlotWidget::wheelEvent(QWheelEvent* e) {
    const double requested = std::exp(e->angleDelta().y() / 900.0);
    const QPointF cursor = e->position();
    const AxisView* selected = nullptr;
    bool xOnly = false, yOnly = false;
    for (const auto& axis : axes_) {
        if (QRectF(axis.rect.left(), axis.rect.bottom(), axis.rect.width(), 45).contains(cursor)) {
            selected = &axis; xOnly = true; break;
        }
        if (QRectF(axis.rect.left()-58, axis.rect.top(), 58, axis.rect.height()).contains(cursor)) {
            selected = &axis; yOnly = true; break;
        }
        if (axis.rect.contains(cursor)) selected = &axis;
    }
    if(view==View::Layout && equalLayoutAxes){xOnly=false;yOnly=false;}
    const double oldZoom = zoom, oldX = zoomX, oldY = zoomY;
    if (xOnly) zoomX = std::clamp(zoomX * requested, .05, 100.);
    else if (yOnly) zoomY = std::clamp(zoomY * requested, .05, 100.);
    else zoom = std::clamp(zoom * requested, .2, 8.);
    if (selected) {
        const double u = std::clamp((cursor.x()-selected->rect.left())/selected->rect.width(),0.,1.);
        const double v = std::clamp((selected->rect.bottom()-cursor.y())/selected->rect.height(),0.,1.);
        if (!yOnly) panX += (u-.5)*(selected->xmax-selected->xmin)*
            (1-oldZoom*oldX/(zoom*zoomX))/selected->baseXSpan;
        if (!xOnly) panY += (v-.5)*(selected->ymax-selected->ymin)*
            (1-oldZoom*oldY/(zoom*zoomY))/selected->baseYSpan;
    }
    emit viewChanged(zoom); e->accept(); update();
}
void PlotWidget::mousePressEvent(QMouseEvent* e) {
    if (view == View::Scene && officePresentation) {
        QRectF cube(width() - 94, 50, 68, 68);
        if (cube.contains(e->position())) {
            QPointF local = e->position() - cube.topLeft();
            if (local.y() < 27) {
                pitch = 90;
                yaw = 0;
            } else if (local.x() < 34) {
                pitch = 0;
                yaw = 90;
            } else {
                pitch = 0;
                yaw = 0;
            }
            update();
            return;
        }
    }
    lastMouse = e->pos();
    if (select && e->button() == Qt::LeftButton) {
        double nearest = 28;
        int found = -1;
        for (size_t i = 0; i < targets.size(); ++i) {
            double d = QLineF(targets[i], e->position()).length();
            if (d < nearest) {
                nearest = d;
                found = int(i);
            }
        }
        if (found >= 0)
            select(found);
    }
}
void PlotWidget::mouseMoveEvent(QMouseEvent* e) {
    for (const auto& a : axes_) if (a.rect.contains(e->position())) {
        const double x=a.xmin+(e->position().x()-a.rect.left())/a.rect.width()*(a.xmax-a.xmin);
        const double y=a.ymax-(e->position().y()-a.rect.top())/a.rect.height()*(a.ymax-a.ymin);
        emit cursorPosition(QString("%1: %2   %3: %4").arg(a.xLabel.isEmpty()?"X":a.xLabel).arg(x,0,'g',9).arg(a.yLabel.isEmpty()?"Y":a.yLabel).arg(y,0,'g',9));
        if(e->buttons() & (Qt::MiddleButton | Qt::RightButton)) {
            panX-=(e->position().x()-lastMouse.x())/a.rect.width()*(a.xmax-a.xmin)/a.baseXSpan;
            panY+=(e->position().y()-lastMouse.y())/a.rect.height()*(a.ymax-a.ymin)/a.baseYSpan;
            lastMouse=e->pos();setCursor(Qt::ClosedHandCursor);update();
        } else unsetCursor();
        break;
    }
    if (view == View::Scene && (e->buttons() & Qt::LeftButton)) {
        yaw += (e->position().x() - lastMouse.x()) * .5;
        pitch = std::clamp(pitch + (e->position().y() - lastMouse.y()) * .5, -85., 85.);
        lastMouse = e->pos();
        update();
    }
}
void PlotWidget::mouseReleaseEvent(QMouseEvent* e){unsetCursor();QWidget::mouseReleaseEvent(e);}
void PlotWidget::leaveEvent(QEvent* e){emit cursorPosition({});unsetCursor();QWidget::leaveEvent(e);}
static void drawTicks(QPainter& painter, const PlotWidget::AxisView& axis, bool grid) {
    auto r=axis.rect;
    for (bool horizontal : {true, false}) {
        const double lo=horizontal ? axis.xmin : axis.ymin, hi=horizontal ? axis.xmax : axis.ymax;
        for (double value : plotScale::ticks(lo,hi,horizontal?r.width():r.height(),horizontal?72.:40.)) {
            const double u=(value-lo)/(hi-lo);
            const double x=r.left()+r.width()*u, y=r.bottom()-r.height()*u;
            if (grid || value==0) {
                painter.setPen(value==0 ? QColor("#849cb2") : QColor("#e5edf4"));
                if (horizontal) painter.drawLine(QPointF(x,r.top()),QPointF(x,r.bottom()));
                else painter.drawLine(QPointF(r.left(),y),QPointF(r.right(),y));
            }
            painter.setPen(QColor("#536b80"));
            const auto label=QString::number(value==0?0:value,'g',6);
            if (horizontal) painter.drawText(QRectF(x-37,r.bottom()+3,74,18),Qt::AlignCenter,label);
            else painter.drawText(QRectF(r.left()-57,y-9,53,18),Qt::AlignRight,label);
        }
    }
}

void PlotWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), Qt::white);
    const bool toolbar = findChild<QToolBar*>("plotToolbar", Qt::FindDirectChildrenOnly) != nullptr;
    axes_.clear();
    QRectF area(58, 52, width() - 90, height() - 105);
    if (view == View::DetectorProfile)
        area = QRectF(58, 80, width() - 375, height() - 175);
    if (officePresentation && view == View::Scene)
        area = QRectF(14, toolbar ? 42 : 14, width() - 28, height() - (toolbar ? 56 : 28));
    p.setPen(QColor("#244565"));
    QFont title = font();
    title.setPointSize(13);
    title.setBold(true);
    p.setFont(title);
    if (!officePresentation)
        p.drawText(QRectF(20, 12, width() - 40, 26), viewName(view));
    p.setFont(font());
    if (!data_) {
        p.drawText(area, Qt::AlignCenter, "Нет данных");
        return;
    }
    auto& d = *data_;
    const auto warning = (requiresFormalGeometry(d.project.system)?QString("ФОРМАЛЬНОЕ РЕШЕНИЕ — физически недостоверная геометрия. "):QString())+zemaxAnalysisWarning(d.project.workspace);
    if (!warning.isEmpty()) {
        const QRectF banner(area.left(), area.top(), area.width(), 32);
        p.save();
        p.fillRect(banner, QColor("#fff3cd"));
        p.setPen(QColor("#79530a"));
        p.drawText(banner.adjusted(4, 0, -4, 0), Qt::AlignVCenter | Qt::TextWordWrap, warning);
        p.restore();
        area.setTop(banner.bottom() + 4);
    }
    auto& cat = d.project.catalog;
    SequentialSystem physical;
    try { physical = resolvedSystem(d.project.system, cat); }
    catch (const std::exception& e) {
        p.drawText(area, Qt::AlignCenter | Qt::TextWordWrap, QString::fromUtf8(e.what()));
        return;
    }
    const auto& sys = physical;
    if((hasCoordinates(sys)||usesAdvancedSurfaces(sys)) && view!=View::Layout && view!=View::Spot && view!=View::RMS && view!=View::GeometricMTF && view!=View::Scene && view!=View::Detector && view!=View::DetectorProfile &&
       !(sys.afocalImageSpace && view == View::Fan)) {
        p.drawText(area,Qt::AlignCenter|Qt::TextWordWrap,"Этот анализ локальных систем ещё не аттестован. Доступны схема, пятно, RMS, геометрическая MTF и первый порядок 4×4.");return;
    }
    if (!d.error.isEmpty() && view != View::Layout) {
        p.drawText(area, Qt::AlignCenter | Qt::TextWordWrap, d.error);
        return;
    }
    if (view == View::Detector && officePresentation) {
        const double top = toolbar ? 46 : 20;
        const double side = std::max(40., std::min(height() - top - 28., width() * .28));
        const QRectF mapRect(55, top, side, side);
        const DetectorData* detector = nullptr;
        const SceneTrace* scene = d.scene ? &*d.scene : nullptr;
        if (scene && !scene->detectors.empty())
            detector = &scene->detectors[std::min(size_t(d.detector), scene->detectors.size() - 1)];
        double maximum = 0, mean = 0;
        p.fillRect(mapRect, QColor("#292348"));
        if (detector) {
            const auto& dt = *detector;
            maximum = *std::max_element(dt.watts.begin(), dt.watts.end()) / dt.cellArea;
            mean = dt.totalPower() / (dt.cellArea * dt.nx * dt.ny);
            QImage image(dt.nx, dt.ny, QImage::Format_RGB32);
            for (int y = 0; y < dt.ny; ++y)
                for (int x = 0; x < dt.nx; ++x) {
                    double t = maximum > 0 ? dt.watts[y * dt.nx + x] / dt.cellArea / maximum : 0;
                    if (logarithmic)
                        t = std::log10(1 + 999 * t) / 3;
                    image.setPixelColor(x, dt.ny - 1 - y, heat(t));
                }
            const auto& object = d.project.scene.objects.at(dt.objectIndex);
            const double spanX=object.size.x,spanY=object.size.y;
            const double xmin=panX*spanX-spanX/(2*zoom*zoomX),xmax=panX*spanX+spanX/(2*zoom*zoomX);
            const double ymin=panY*spanY-spanY/(2*zoom*zoomY),ymax=panY*spanY+spanY/(2*zoom*zoomY);
            axes_.push_back({mapRect,xmin,xmax,ymin,ymax,spanX,spanY,"X, мм","Y, мм"});
            p.drawImage(mapRect,image,QRectF((xmin/spanX+.5)*dt.nx,(.5-ymax/spanY)*dt.ny,
                                           (xmax-xmin)/spanX*dt.nx,(ymax-ymin)/spanY*dt.ny));
            drawTicks(p,axes_.back(),false);
        } else {
            p.setPen(QColor("#ddd9ea"));
            p.drawText(mapRect.adjusted(8, 8, -8, -8), Qt::AlignCenter | Qt::TextWordWrap,
                       "Запустите трассировку\nдля расчёта карты");
        }
        p.setPen(QColor("#b4c4d3"));
        p.drawRect(mapRect);
        const double barX = mapRect.right() + 16;
        for (int i = 0; i < 100; ++i)
            p.fillRect(QRectF(barX, top + i * side / 100, 13, side / 100 + 1), heat(1 - i / 100.));
        QFont small = font();
        small.setPixelSize(10);
        p.setFont(small);
        p.setPen(QColor("#7a8b9a"));
        p.drawText(QRectF(barX - 4, top - 17, 72, 12), "Вт/мм²");
        for (int i = 0; i < 5; ++i) {
            double t = 1 - i / 4.;
            double value = logarithmic ? maximum * (std::pow(1000., t) - 1) / 999 : maximum * t;
            p.drawText(QRectF(barX + 18, top + i * side / 4. - 5, 62, 14),
                       QString::number(value, 'g', 3));
        }
        const double left = barX + 91;
        QFont bold = font();
        bold.setPixelSize(12);
        bold.setBold(true);
        p.setFont(bold);
        p.setPen(QColor("#245f99"));
        p.drawText(QRectF(left, top + 3, width() - left - 12, 20), "Результаты расчёта");
        auto percentage = [&](size_t n) {
            return QString("%1 (%2 %)")
                .arg(n)
                .arg(scene && scene->launched ? 100. * n / scene->launched : 0, 0, 'f', 1);
        };
        auto power = [](double v) { return QString::number(v, 'g', 5) + " Вт"; };
        QStringList labels = {
            "Трассировано лучей",    "Достигло детектора",    "Поглощено телами",
            "Потеряно вне сцены",    "Максимум облучённости", "Средняя облучённость",
            "Мощность на детекторе", "Предел сегментов",      "Время расчёта"};
        QStringList values = {scene ? QString::number(scene->launched) : "—",
                                    detector ? percentage(detector->hits) : "—",
                                    scene ? percentage(scene->absorbed) : "—",
                                    scene ? percentage(scene->escaped) : "—",
                                    detector ? QString::number(maximum, 'g', 5) + " Вт/мм²" : "—",
                                    detector ? QString::number(mean, 'g', 5) + " Вт/мм²" : "—",
                                    detector ? power(detector->totalPower()) : "—",
                                    scene ? power(scene->truncatedPower) : "—",
                                    scene ? QString::number(scene->seconds, 'f', 3) + " с" : "—"};
        if (scene && scene->bulkAbsorbedPower > 0) {
            labels.append("Поглощено в объёме");
            values.append(power(scene->bulkAbsorbedPower));
        }
        const double gap = std::min(20., (side - 30) / labels.size());
        const double valueX = std::min(left + 235., width() - 168.);
        for (int i = 0; i < labels.size(); ++i) {
            const double y = top + 29 + i * gap;
            p.setFont(small);
            p.setPen(QColor("#75889c"));
            p.drawText(QRectF(left, y, std::max(80., valueX - left - 10), gap), Qt::AlignVCenter,
                       labels[i]);
            p.setFont(bold);
            p.setPen(QColor("#20364d"));
            p.drawText(QRectF(valueX, y, width() - valueX - 14, gap), Qt::AlignVCenter, values[i]);
        }
        return;
    }
    auto axes = [&](double xmin, double xmax, double ymin, double ymax, QString xl, QString yl) {
        if (xmax <= xmin)
            xmax = xmin + 1;
        if (ymax <= ymin)
            ymax = ymin + 1;
        if(xl.endsWith("мм") && yl.endsWith("мм")) {
            const double cx=(xmin+xmax)/2,cy=(ymin+ymax)/2;
            const double units=std::max((xmax-xmin)/area.width(),(ymax-ymin)/area.height());
            xmin=cx-units*area.width()/2;xmax=cx+units*area.width()/2;
            ymin=cy-units*area.height()/2;ymax=cy+units*area.height()/2;
        }
        const double baseX = xmax-xmin, baseY = ymax-ymin;
        const double cx = (xmin+xmax)/2 + panX*baseX, cy = (ymin+ymax)/2 + panY*baseY;
        const double dx = baseX/(2*zoom*zoomX), dy = baseY/(2*zoom*zoomY);
        xmin = cx-dx; xmax = cx+dx; ymin = cy-dy; ymax = cy+dy;
        axes_.push_back({area,xmin,xmax,ymin,ymax,baseX,baseY,xl,yl});
        drawTicks(p,axes_.back(),grid);
        p.setPen(QColor("#d0deec"));
        p.drawRect(area);
        p.setPen(QColor("#637b8e"));
        {
            p.drawText(QRectF(area.left(), height() - 24, area.width(), 18), Qt::AlignCenter, xl);
            p.drawText(QRectF(20, 35, width() - 40, 18), Qt::AlignLeft, yl);
        }
        return [=](double x, double y) {
            return QPointF(area.left() + (x - xmin) / (xmax - xmin) * area.width(),
                           area.bottom() - (y - ymin) / (ymax - ymin) * area.height());
        };
    };
    targets.clear();
    const auto visibleSurface = [&](size_t index) {
        return sys.surfaces[index].enabled && index+1 >= size_t(d.layoutStart) && (!d.layoutEnd || index+1 <= size_t(d.layoutEnd));
    };
    const auto visibleRayPoint = [&](const RayTrace& path, size_t index) {
        if (index == 0) return d.layoutStart == 0;
        if (index > path.surfaceIndices.size()) return d.layoutEnd == 0;
        return visibleSurface(path.surfaceIndices[index-1]);
    };
    if(view==View::Layout && (std::any_of(sys.surfaces.begin(),sys.surfaces.end(),[](const auto& a){return !a.enabled || a.poseOrder!=CoordinateOrder::TranslateThenTilt;}) || d.project.workspace.contains("globalOriginSurface") || hasCoordinates(sys) || usesAdvancedSurfaces(sys) ||
                              layoutProjection!=0 || d.layoutStart>0 || d.layoutEnd>0)) {
        try {
            const auto frames=sequentialFrames(sys,cat);const auto clear=clearSemiDiameters(sys);
            const auto origin=globalCoordinateOrigin(d.project);
            auto xy=[&](Vec3 p){p=p-origin;return layoutProjection==0 ? QPointF(p.z,p.y) : layoutProjection==1 ? QPointF(p.z,p.x) : QPointF(p.x,p.y);};
            double xmin=0,xmax=0,ymin=0,ymax=0;
            auto include=[&](Vec3 p){const auto a=xy(p);xmin=std::min(xmin,a.x());xmax=std::max(xmax,a.x());ymin=std::min(ymin,a.y());ymax=std::max(ymax,a.y());};
            std::vector<std::vector<Vec3>> faces;
            for(size_t i=0;i<sys.surfaces.size();++i) {
                for(int meridian=0;meridian<2;++meridian) {
                    std::vector<Vec3> line;
                    for(int k=0;k<=80;++k){const double h=(2.*k/80-1)*clear[i];const auto p=frames.surfaces[i].world({meridian?h:0,meridian?0:h,sag(sys.surfaces[i],meridian?h:0,meridian?0:h)});line.push_back(p);if (visibleSurface(i)) include(p);}
                    faces.push_back(std::move(line));
                }
            }
            const double extent=std::max(3.,sys.pupilDiameter);
            if (!d.layoutEnd) for(Vec3 p:{Vec3{extent,0,0},Vec3{-extent,0,0},Vec3{0,extent,0},Vec3{0,-extent,0}})include(frames.image.world(p));
            std::vector<std::pair<size_t,RayTrace>> rays;
            for(size_t f=0;f<sys.fields.size();++f)for(int j=0;j<std::clamp(d.layoutRays,3,101);++j) {
                if (d.onlySelectedLayoutField && f != size_t(d.field)) continue;
                const double h=2.*j/(std::clamp(d.layoutRays,3,101)-1)-1;
                try {auto path=trace(sys,cat,pupilRay(sys,cat,sys.fields[f],sys.wavelengths[sys.primary].um,layoutProjection==1?h:0,layoutProjection==1?0:h),!sys.afocalImageSpace);for (size_t k=0;k<path.points.size();++k) if (visibleRayPoint(path,k)) include(path.points[k]);rays.push_back({f,std::move(path)});}catch(const std::exception&){}
            }
            double sx=2.3*std::max({5.,std::abs(xmin),std::abs(xmax)}),sy=2.3*std::max({5.,std::abs(ymin),std::abs(ymax)});
            const double aspect=area.width()/area.height();sx=std::max(sx,sy*aspect);sy=std::max(sy,sx/aspect);
            auto map=axes(-sx/2,sx/2,-sy/2,sy/2,
                layoutProjection==2?"X, мм":"Z, мм",layoutProjection==1?"X, мм":"Y, мм");
            auto project=[&](Vec3 p){const auto a=xy(p);return map(a.x(),a.y());};
            p.save();p.setClipRect(area);
            p.setPen(QPen(QColor("#bdcbd6"),1,Qt::DashLine));
            QPolygonF axis;for(size_t i=0;i<frames.nominal.size();++i) if (visibleSurface(i)) axis<<project(frames.nominal[i].position);if (!d.layoutEnd) axis<<project(frames.image.position);p.drawPolyline(axis);
            for(size_t i=0;i<sys.surfaces.size();++i) {
                targets.push_back(project(frames.surfaces[i].position));if(d.hidden.contains(int(i)) || !visibleSurface(i))continue;
                p.setPen(QPen(int(i)==d.selected?QColor("#ea9c36"):sys.surfaces[i].kind==SurfaceKind::Mirror?QColor("#555c72"):QColor("#3c7aaa"),int(i)==d.selected?3:2));
                for(size_t j=0;j<2;++j){
                    QPolygonF line;QPainterPath active;bool open=false;
                    for(const auto& point:faces[2*i+j]){line<<project(point);const auto q=frames.surfaces[i].local(point);
                        if(insideSurfaceAperture(sys.surfaces[i],q.x,q.y)){if(!open)active.moveTo(project(point));else active.lineTo(project(point));open=true;}else open=false;}
                    const auto pen=p.pen();p.setPen(QPen(QColor("#a5b4c5"),1,Qt::DashLine));p.drawPolyline(line);p.setPen(pen);p.drawPath(active);
                }
                const auto& surface=sys.surfaces[i];const auto& mask=surface.aperture;
                if(mask.shape!=ApertureShape::Circle) {
                    QPolygonF mechanical;
                    for(int k=0;k<=100;++k){const double angle=2*pi*k/100,x=clear[i]*cos(angle),y=clear[i]*sin(angle),z=sag(surface,x,y);if(std::isfinite(z))mechanical<<project(frames.surfaces[i].world({x,y,z}));}
                    p.setPen(QPen(QColor("#a5b4c5"),1,Qt::DashLine));p.drawPolyline(mechanical);
                }
                for(int border=0;border<(mask.obscuration>0?2:1);++border) {
                    QPolygonF line;
                    for(int k=0;k<=100;++k){const double angle=2*pi*k/100;double x=0,y=0;
                        if(border){x=mask.obscuration*cos(angle);y=mask.obscuration*sin(angle);}
                        else if(mask.shape==ApertureShape::Rectangle){const double t=4.*k/100;const int side=std::min(3,int(t));const double f=t-side;
                            x=side==0?-mask.halfX+2*mask.halfX*f:side==1?mask.halfX:side==2?mask.halfX-2*mask.halfX*f:-mask.halfX;
                            y=side==0?-mask.halfY:side==1?-mask.halfY+2*mask.halfY*f:side==2?mask.halfY:mask.halfY-2*mask.halfY*f;
                        }else{x=(mask.shape==ApertureShape::Circle?clear[i]:mask.halfX)*cos(angle);y=(mask.shape==ApertureShape::Circle?clear[i]:mask.halfY)*sin(angle);}
                        const double z=sag(surface,x,y);if(std::isfinite(z))line<<project(frames.surfaces[i].world({x,y,z}));
                    }
                    p.setPen(QPen(border?QColor("#202b3a"):QColor("#3c7aaa"),border?2:1));p.drawPolyline(line);
                }
                if(sys.surfaces[i].coordinates.mode!=CoordinateMode::None){p.setPen(QColor("#9467bd"));p.drawText(project(frames.nominal[i].position)+QPointF(5,-8),QString("CB %1").arg(i+1));}
            }
            for (const auto& [field, path] : rays) {
                const auto color = colors[field % 5];
                p.setPen(QPen(color, 1.1));
                QPolygonF line;
                const size_t solid = path.points.size() - size_t(path.backwardImageProjection);
                for (size_t k = 0; k < solid; ++k)
                    if (visibleRayPoint(path, k)) line << project(path.points[k]);
                p.drawPolyline(line);
                if (path.backwardImageProjection && visibleRayPoint(path, solid)) {
                    p.setPen(QPen(color, 1.1, Qt::DashLine));
                    p.drawLine(project(path.exitPoint), project(path.image));
                }
            }
            p.setPen(QPen(QColor("#68a448"),2));
            if (!d.layoutEnd && !sys.afocalImageSpace) for(int j=0;j<2;++j)p.drawLine(project(frames.image.world(j?Vec3{-extent,0,0}:Vec3{0,-extent,0})),project(frames.image.world(j?Vec3{extent,0,0}:Vec3{0,extent,0})));
            p.restore();p.setPen(QColor("#20364d"));p.drawText(QRectF(area.left()+8,area.top()+4,area.width()-16,36),usesAdvancedSurfaces(sys)?"Глобальная проекция · цвет — апертура · чёрный — экран · пунктир — механический контур":"Глобальная проекция · CB — преобразование координат · зелёный — локальное изображение");
        }catch(const std::exception& e){p.setPen(QColor("#9b392e"));p.drawText(area,Qt::AlignCenter|Qt::TextWordWrap,QString::fromUtf8(e.what()));}
        return;
    }
    if (view == View::Layout) {
        auto verts = sys.vertices();
        if (verts.empty()) {p.drawText(area,Qt::AlignCenter,"Добавьте поверхность");return;}
        double length = std::max(sys.imageZ(), verts.back() + 5),
               height = std::max(15., sys.pupilDiameter * 1.2);
        for (auto& s : sys.surfaces)
            height = std::max(height, s.semiDiameter * 1.3);
        for (auto field : sys.fields) {
            try {height = std::max(height,std::abs(tan(angularField(sys,cat,field).y*deg)*length)*1.15+10);}
            catch(const std::exception&) {}
        }
        const double spanZ=std::max({30.,length+5.,std::abs(sys.imageZ())+5.});
        auto map = axes(-spanZ, spanZ, -height, height, "Z, мм", "Y, мм");
        p.save();
        p.setClipRect(area);
        p.setPen(QPen(QColor("#bdcbd6"), 1, Qt::DashLine));
        p.drawLine(map(-25, 0), map(length + 5, 0));
        const auto clear = clearSemiDiameters(sys);
        const bool centered = std::all_of(sys.surfaces.begin(),sys.surfaces.end(),[](const Surface& face){
            return face.decenter.norm2()==0 && face.tilt.norm2()==0 && face.kind!=SurfaceKind::Mirror;
        });
        if(centered) {
            // Fill material between currently existing interfaces. Smaller inner
            // surfaces can end inside an enclosing shell (the crystalline lens).
            std::vector<double> levels{0};
            const double extent=*std::max_element(clear.begin(),clear.end());
            for(int j=0;j<=160;++j)levels.push_back(-extent+2*extent*j/160);
            for(double r:clear){levels.push_back(-r);levels.push_back(r);}
            std::sort(levels.begin(),levels.end());
            levels.erase(std::unique(levels.begin(),levels.end()),levels.end());
            QPainterPath volumes;volumes.setFillRule(Qt::WindingFill);
            for(size_t band=0;band+1<levels.size();++band) {
                const double y0=levels[band],y1=levels[band+1],mid=(y0+y1)/2;
                size_t previous=SIZE_MAX;
                for(size_t i=0;i<sys.surfaces.size();++i) {
                    if (sys.surfaces[i].kind != SurfaceKind::Refract) continue;
                    // An air boundary ends the glass even if this band lies outside its face.
                    if (std::abs(mid) > clear[i]) {
                        if (sys.surfaces[i].material == "AIR") previous = SIZE_MAX;
                        continue;
                    }
                    if(previous!=SIZE_MAX && sys.surfaces[previous].material!="AIR" &&
                       !d.hidden.contains(int(previous)) && !d.hidden.contains(int(i))) {
                        QPolygonF region;
                        for(auto [face,y] : {std::pair{previous,y0},std::pair{previous,y1},std::pair{i,y1},std::pair{i,y0}})
                            region << map(verts[face]+sag(sys.surfaces[face],0,y),y);
                        volumes.addPolygon(region);volumes.closeSubpath();
                    }
                    previous=i;
                }
            }
            p.fillPath(volumes,QColor(100,163,212,55));
        }
        p.setBrush(Qt::NoBrush);
        for (size_t i = 0; i < sys.surfaces.size(); ++i) {
            auto& s = sys.surfaces[i];
            Pose pose{{s.decenter.x, s.decenter.y, verts[i] + s.decenter.z}, s.tilt};
            QPainterPath path;
            for (int k = 0; k <= 100; ++k) {
                double y = (2. * k / 100 - 1) * clear[i];
                Vec3 pos = pose.world({0, y, sag(s, 0, y)});
                QPointF point = map(pos.z, pos.y);
                if (k == 0)
                    path.moveTo(point);
                else
                    path.lineTo(point);
            }
            targets.push_back(map(verts[i], 0));
            if (d.hidden.contains(int(i)))
                continue;
            p.setPen(QPen(int(i) == d.selected ? QColor("#ea9c36") : QColor("#3c7aaa"),
                          int(i) == d.selected ? 3 : 2));
            const auto facePath=path;
            if (!centered && s.kind == SurfaceKind::Refract && s.material != "AIR" && i + 1 < sys.surfaces.size()) {
                auto& back = sys.surfaces[i + 1];
                for (int k = 100; k >= 0; --k) {
                    double y = (2. * k / 100 - 1) * std::min(clear[i], clear[i+1]);
                    path.lineTo(map(verts[i + 1] + sag(back, 0, y), y));
                }
                path.closeSubpath();
                p.fillPath(path, QColor(100, 163, 212, 55));
            }
            p.drawPath(facePath);
            if (i == sys.stop) {
                p.setPen(QPen(QColor("#d56055"), 3));
                p.drawLine(map(verts[i], s.semiDiameter), map(verts[i], s.semiDiameter + 4));
                p.drawLine(map(verts[i], -s.semiDiameter), map(verts[i], -s.semiDiameter - 4));
            }
        }
        if (d.error.isEmpty()) for (size_t fi = 0; fi < sys.fields.size(); ++fi) {
            if (d.onlySelectedLayoutField && fi != size_t(d.field)) continue;
            const int rays = std::clamp(d.layoutRays,3,101);
            for (int j = 0; j < rays; ++j) {
                RayTrace t;
                try { t = trace(sys,cat,pupilRay(sys,cat,sys.fields[fi],sys.wavelengths[sys.primary].um,0,2.0*j/(rays-1)-1),!sys.afocalImageSpace); }
                catch(const std::exception&) {continue;}
                p.setPen(QPen(colors[fi % 5], lineWidth));
                QPolygonF line;
                const size_t solid = t.points.size() - size_t(t.backwardImageProjection);
                for (size_t k = 0; k < solid; ++k) {
                    const auto& point = t.points[k];
                    line << map(point.z, point.y);
                }
                p.drawPolyline(line);
                if (t.backwardImageProjection) {
                    p.setPen(QPen(colors[fi % 5], lineWidth, Qt::DashLine));
                    p.drawLine(map(t.exitPoint.z, t.exitPoint.y), map(t.image.z, t.image.y));
                }
            }
        }
        p.setPen(QPen(QColor("#68a448"), 2));
        if (!sys.afocalImageSpace) p.drawLine(map(sys.imageZ(), -height), map(sys.imageZ(), height));
        p.restore();
        if (!d.error.isEmpty() || !d.geometryWarning.isEmpty()) {
            p.setPen(d.error.isEmpty()?QColor("#79530a"):QColor("#9b392e"));
            p.drawText(QRectF(area.left()+175,area.top()+5,std::max(60.,area.width()-185),48), Qt::TextWordWrap,d.error.isEmpty()?d.geometryWarning:d.error);
        }
        if (officePresentation) {
            QRectF legend(area.left() + 14, area.top() + 14, 150, 32 + sys.fields.size() * 14);
            p.setPen(QColor("#cbdbea"));
            p.setBrush(Qt::white);
            p.drawRoundedRect(legend, 2, 2);
            QFont f = font();
            f.setPixelSize(11);
            f.setBold(true);
            p.setFont(f);
            p.setPen(QColor("#20364d"));
            p.drawText(legend.adjusted(10, 6, -5, -5), "Поля зрения");
            f.setPixelSize(10);
            f.setBold(false);
            p.setFont(f);
            for (size_t i = 0; i < sys.fields.size(); ++i) {
                double y = legend.top() + 32 + i * 14;
                p.setPen(QPen(colors[i % 5], 1.5));
                p.drawLine(QPointF(legend.left() + 10, y), QPointF(legend.left() + 30, y));
                p.setPen(QColor("#7a8b9a"));
                p.drawText(QRectF(legend.left() + 38, y - 7, 100, 14),
                           (sys.fields[i].x == 0 ? QString::number(sys.fields[i].y, 'g', 3)
                               : QString("(%1, %2)").arg(sys.fields[i].x, 0, 'g', 3).arg(sys.fields[i].y, 0, 'g', 3))
                               + " " + QString::fromUtf8(fieldUnit(sys.fieldType)));
            }
            p.setPen(QColor("#d75351"));
            p.drawText(map(verts[sys.stop], sys.surfaces[sys.stop].semiDiameter + 5) +
                           QPointF(-16, -4),
                       "STOP");
            p.setPen(QColor("#68a448"));
            const auto label = map(sys.imageZ(), height * .77) + QPointF(-72, -5);
            p.drawText(QRectF(label, QSizeF(95, 34)), Qt::AlignLeft, "Плоскость\nизображения");
        }
    } else if (view == View::Spot) {
        if (d.spots.empty())
            return;
        const auto& sp = d.spots.at(std::min(size_t(d.field), d.spots.size() - 1));
        if (!std::isfinite(sp.rms)) {
            p.drawText(area, Qt::AlignCenter, QString("%1 · %2 из %3 лучей · RMS недоступен")
                       .arg(sp.traceFailed() ? "Ошибка трассировки" : "Нет мощности")
                       .arg(sp.samples.size()).arg(sp.launched));
            return;
        }
        const double units = d.angularSpots ? arcminutesPerRadian : spotInMillimeters ? 1 : 1000;
        const QString unit = d.angularSpots ? "угл. мин" : spotInMillimeters ? "мм" : "мкм";
        const double limit = std::max(d.angularSpots ? .2 : .001 * units, sp.maxRadius * 1.15 * units);
        const double aspect = std::max(.01, area.width() / std::max(1., area.height()));
        const double lx = limit * std::max(1., aspect), ly = limit * std::max(1., 1/aspect);
        auto map = axes(-lx, lx, -ly, ly, "X, " + unit, "Y, " + unit + " · пятно");
        p.save();
        p.setClipRect(area);
        for (const auto& sample : sp.samples) {
            size_t wave = 0;
            for (size_t i = 0; i < sys.wavelengths.size(); ++i)
                if (std::abs(sys.wavelengths[i].um - sample.wavelength) < 1e-9)
                    wave = i;
            p.setPen(Qt::NoPen);
            p.setBrush(colors[wave % 5]);
            const auto point=map((sample.image.x-sp.centroid.x)*units,(sample.image.y-sp.centroid.y)*units);
            if(markerShape==1){p.setPen(QPen(colors[wave%5],lineWidth));p.drawLine(point+QPointF(-markerRadius,0),point+QPointF(markerRadius,0));p.drawLine(point+QPointF(0,-markerRadius),point+QPointF(0,markerRadius));}
            else if(markerShape==2)p.drawRect(QRectF(point-QPointF(markerRadius,markerRadius),QSizeF(2*markerRadius,2*markerRadius)));
            else p.drawEllipse(point,markerRadius,markerRadius);
        }
        p.restore();
        p.setPen(QColor("#637b8e"));
        p.drawText(QRectF(area.left() + 10, area.top() + 8, 350, 20),
                   (sp.traceFailed() ? (warning.isEmpty() ? QString("Ошибка трассировки · RMS недоступен") : QString("Недостоверный RMS %1 %2").arg(sp.rms * units, 0, 'g', 5).arg(unit))
                                     : QString("RMS %1 %2").arg(sp.rms * units, 0, 'g', 5).arg(unit))
                       + QString(" · лучи %1/%2").arg(sp.samples.size()).arg(sp.launched));
        if (sp.samples.size() < sp.launched) {
            p.drawText(QRectF(area.left()+10, area.top()+28, area.width()-20, 20),
                       QString("Отсечено %1 · промахов %2 · ПВО %3 · не наведено %4%5")
                       .arg(sp.launched-sp.samples.size()-sp.missed-sp.totalInternalReflection-sp.invalid)
                       .arg(sp.missed).arg(sp.totalInternalReflection).arg(sp.invalid)
                       .arg(sp.chiefFailed ? " · не прошёл главный луч" : ""));
        }
    } else if (view == View::Fan) {
        if (!d.fanError.isEmpty()) {
            p.drawText(area, Qt::AlignCenter | Qt::TextWordWrap, d.fanError);
            return;
        }
        const auto& fan = d.fan;
        if (fan.wavelengths.empty())
            return;
        double limit = 1;
        for (const auto* curve : {&fan.tangential, &fan.sagittal})
            for (const auto& series : curve->y)
                for (double value : series)
                    if (std::isfinite(value))
                        limit = std::max(limit, std::abs(value) * 1.1);

        QFont small = font();
        small.setPixelSize(11);
        p.setFont(small);
        for (size_t wave = 0; wave < fan.wavelengths.size(); ++wave) {
            double x = 58 + wave * 110;
            p.setPen(QPen(colors[wave % 5], lineWidth));
            p.drawLine(QPointF(x, 49), QPointF(x + 20, 49));
            p.setPen(QColor("#637b8e"));
            p.drawText(QRectF(x + 25, 41, 82, 18),
                       QString::number(fan.wavelengths[wave] * 1000, 'f', 1) + " нм");
        }
        const double gap = 88;
        const double panelWidth = (area.width() - gap) / 2;
        for (int plane = 0; plane < 2; ++plane) {
            QRectF panel(area.left() + plane * (panelWidth + gap), 83, panelWidth, height() - 151);
            const auto& curve = plane ? fan.sagittal : fan.tangential;
            const double xmin = -1/ (zoom*zoomX) + panX*2;
            const double xmax = 1/ (zoom*zoomX) + panX*2;
            const double ymin = -limit/(zoom*zoomY) + panY*2*limit;
            const double ymax = limit/(zoom*zoomY) + panY*2*limit;
            axes_.push_back({panel,xmin,xmax,ymin,ymax,2,2*limit,"Координата зрачка",d.fan.angular?"Угол, угл. мин":"Аберрация, мкм"});
            auto map = [&](double x, double y) {
                return QPointF(panel.left()+(x-xmin)/(xmax-xmin)*panel.width(),
                               panel.bottom()-(y-ymin)/(ymax-ymin)*panel.height());
            };
            p.setPen(QColor("#245c8d"));
            const QString title = plane ? "Сагиттальная аберрация" : "Тангенциальная аберрация";
            p.drawText(QRectF(panel.left(), 61, panel.width(), 18), Qt::AlignCenter,
                       title + (fan.angular ? ", угл. мин" : ", мкм"));
            drawTicks(p,axes_.back(),grid);
            p.setPen(QColor("#d0deec"));
            p.drawRect(panel);
            p.setPen(QColor("#637b8e"));
            p.drawText(QRectF(panel.left(), panel.bottom() + 27, panel.width(), 18),
                       Qt::AlignCenter, plane ? "Координата зрачка S" : "Координата зрачка T");
            p.save();
            p.setClipRect(panel);
            for (size_t wave = 0; wave < curve.y.size(); ++wave) {
                QPainterPath line;
                bool connected = false;
                for (size_t i = 0; i < curve.x.size(); ++i) {
                    double value = curve.y[wave][i];
                    if (!std::isfinite(value)) {
                        connected = false;
                        continue;
                    }
                    if (connected)
                        line.lineTo(map(curve.x[i], value));
                    else
                        line.moveTo(map(curve.x[i], value));
                    connected = true;
                }
                p.setPen(QPen(colors[wave % 5], 1.5));
                p.drawPath(line);
            }
            p.restore();
        }
        p.setPen(QColor("#637b8e"));
        p.drawText(QRectF(20, height() - 21, width() - 40, 18), Qt::AlignCenter,
                   "Отсчёт от главного луча первичной волны; пропуски — отсечённые лучи");
    } else if (view == View::OPD || view == View::Wavefront) {
        if (!d.waveError.isEmpty()) {
            p.drawText(area, Qt::AlignCenter | Qt::TextWordWrap, d.waveError);
            return;
        }
        const auto& wave = d.wave;
        if (wave.samples.empty())
            return;
        double limit = .1;
        for (auto sample : wave.samples)
            limit = std::max(limit, std::abs(sample.opd * 1000 / wave.wavelength));
        if (view == View::OPD) {
            auto map = axes(-1, 1, -limit * 1.1, limit * 1.1, "Координата зрачка Y",
                            "OPD, волн · первичная длина волны");
            QPolygonF samples;
            for (auto sample : wave.samples)
                if (std::abs(sample.px) < 1e-6)
                    samples << QPointF(sample.py, sample.opd * 1000 / wave.wavelength);
            std::sort(samples.begin(), samples.end(),
                      [](QPointF a, QPointF b) { return a.x() < b.x(); });
            QPolygonF poly;
            for (auto point : samples)
                poly << map(point.x(), point.y());
            p.setPen(QPen(colors[0], lineWidth));
            p.save();p.setClipRect(area);p.drawPolyline(poly);p.restore();
        } else {
            const double side = std::min(area.height(), area.width() * .65);
            area.setSize({side, side});
            auto map =
                axes(-1, 1, -1, 1, "Нормированный зрачок X", "OPD, волн · первичная длина волны");
            double spacing = 2.;
            for (auto sample : wave.samples)
                if (sample.px > 1e-6)
                    spacing = std::min(spacing, sample.px);
            p.save();
            p.setClipRect(area);
            p.setPen(Qt::NoPen);
            for (auto sample : wave.samples) {
                double opd = sample.opd * 1000 / wave.wavelength;
                auto point = map(sample.px, sample.py);
                double cell = side * spacing / 2.;
                const double cellX = cell*zoom*zoomX, cellY = cell*zoom*zoomY;
                p.fillRect(QRectF(point.x() - cellX / 2, point.y() - cellY / 2, cellX + .4, cellY + .4),
                           heat(.5 + opd / (2 * limit)));
            }
            p.restore();
            for (int i = 0; i < 100; ++i)
                p.fillRect(
                    QRectF(area.right() + 16, area.top() + i * side / 100, 13, side / 100 + 1),
                    heat(1 - i / 100.));
            p.setPen(QColor("#637b8e"));
            p.drawText(QPointF(area.right() + 34, area.top() + 8), QString::number(limit, 'g', 4));
            p.drawText(QPointF(area.right() + 34, area.bottom()), QString::number(-limit, 'g', 4));
        }
        p.setPen(QColor("#637b8e"));
        p.drawText(QRectF(view == View::Wavefront ? area.right() + 70 : area.right() - 230,
                          view == View::Wavefront ? area.top() + 42 : 35, 220, 42),
                   QString("RMS %1 λ\nPV %2 λ")
                       .arg(wave.rms * 1000 / wave.wavelength, 0, 'g', 4)
                       .arg(wave.pv * 1000 / wave.wavelength, 0, 'g', 4));
    } else if (view == View::MTF) {
        if (!d.diffractionError.isEmpty()) {
            p.drawText(area, Qt::AlignCenter | Qt::TextWordWrap, d.diffractionError);
            return;
        }
        auto& df = d.diffraction;
        if (df.frequency.empty())
            return;
        const bool angular = df.pixelArcmin > 0;
        auto map = axes(0, df.frequency.back(), 0, 1, angular ? "Частота, цикл/угл. мин"
                                                           : "Пространственная частота, пар линий/мм",
                        angular ? "Угловая MTF · X/Y" : d.project.workspace["polychromaticDiffraction"].toBool(false)
                            ? "Полихроматическая MTF · выходной зрачок · X/Y"
                            : "Скалярная монохроматическая MTF · X и Y");
        p.save(); p.setClipRect(area);
        for (int a = 0; a < 2; ++a) {
            QPolygonF line;
            auto& mtf = a ? df.mtfY : df.mtfX;
            for (size_t i = 0; i < mtf.size(); ++i)
                line << map(df.frequency[i], mtf[i]);
            p.setPen(QPen(colors[a], lineWidth));
            p.drawPolyline(line);
        }
        p.restore();
    } else if (view == View::PSF || view == View::Detector) {
        std::vector<double> values;
        int nx = 0, ny = 0;
        double physicalX = 0, physicalY = 0;
        QString unit, summary;
        if (view == View::PSF) {
            if (!d.diffractionError.isEmpty()) {
                p.drawText(area, Qt::AlignCenter | Qt::TextWordWrap, d.diffractionError);
                return;
            }
            auto& df = d.diffraction;
            nx = ny = df.size;
            values = df.psf;
            const bool angular = df.pixelArcmin > 0;
            physicalX = physicalY = (angular ? df.pixelArcmin : df.pixelUm) * nx;
            unit = angular ? "угл. мин" : "мкм";
            summary = angular ? "Угловая PSF\nНормированная энергия"
                : d.project.workspace["polychromaticDiffraction"].toBool(false)
                ? "Полихроматическая PSF\nОбщая шкала изображения" : "Монохроматическая PSF\nНормированная энергия";
        } else {
            if (!d.scene || d.scene->detectors.empty()) {
                p.drawText(area, Qt::AlignCenter, "Запустите трассировку сцены");
                return;
            }
            auto& dt =
                d.scene->detectors.at(std::min(size_t(d.detector), d.scene->detectors.size() - 1));
            auto& o = d.project.scene.objects[dt.objectIndex];
            nx = dt.nx;
            ny = dt.ny;
            physicalX = o.size.x;
            physicalY = o.size.y;
            unit = "мм";
            values = dt.watts;
            for (double& v : values)
                v /= dt.cellArea;
            summary = QString("%1\nМощность %2 Вт\nПопало %3 лучей")
                          .arg(QString::fromStdString(o.name))
                          .arg(dt.totalPower(), 0, 'g', 5)
                          .arg(dt.hits);
        }
        if (values.empty())
            return;
        double maximum = *std::max_element(values.begin(), values.end());
        double side = std::min(area.height(), area.width() * .65);
        area.setSize({side, side * physicalY / physicalX});
        if (area.height() > height() - 100)
            area.setHeight(height() - 100);
        axes(-physicalX / 2, physicalX / 2, -physicalY / 2, physicalY / 2, "X, " + unit,
             "Y, " + unit + (logarithmic ? " · логарифмическая шкала" : " · линейная шкала"));
        QImage image(nx, ny, QImage::Format_RGB32);
        for (int y = 0; y < ny; ++y)
            for (int x = 0; x < nx; ++x) {
                double t = maximum > 0 ? values[y * nx + x] / maximum : 0;
                if (logarithmic)
                    t = std::log10(1 + 999 * t) / 3;
                image.setPixelColor(x, ny - 1 - y, heat(t));
            }
        const auto& bounds = axes_.back();
        const QRectF source((bounds.xmin/physicalX+.5)*nx,(.5-bounds.ymax/physicalY)*ny,
                            (bounds.xmax-bounds.xmin)/physicalX*nx,(bounds.ymax-bounds.ymin)/physicalY*ny);
        p.drawImage(area, image, source);
        drawTicks(p,bounds,false);
        for (int i = 0; i < 100; ++i)
            p.fillRect(QRectF(area.right() + 15, area.top() + i * area.height() / 100, 12,
                              area.height() / 100 + 1),
                       heat(1 - i / 100.));
        p.setPen(QColor("#637b8e"));
        p.drawText(QRectF(area.right() + 40, area.top(), width() - area.right() - 50,
                          height() - area.top() - 20),
                   Qt::TextWordWrap,
                   QString("max %1 %2\n\n%3")
                       .arg(maximum, 0, 'g', 4)
                       .arg(view == View::Detector ? "Вт/мм²" : "")
                       .arg(summary));
    } else if (view == View::RMS) {
        const double scale = d.angularSpots ? arcminutesPerRadian : 1000;
        double limit = 1, maxField = 0;
        std::vector<size_t> order;
        for (size_t i = 0; i < d.spots.size(); ++i) {
            const auto& spot = d.spots[i];
            if ((!spot.traceFailed() || !warning.isEmpty()) && std::isfinite(spot.rms)) limit = std::max(limit, spot.rms * 1.2 * scale);
            maxField = std::max(maxField, std::hypot(sys.fields[i].x, sys.fields[i].y));
            order.push_back(i);
        }
        const auto coordinate = [&](size_t i) { return std::hypot(sys.fields[i].x, sys.fields[i].y); };
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return coordinate(a) < coordinate(b); });
        auto map = axes(0, std::max(1e-3, maxField * 1.12), 0, limit,
                        "Радиальное поле, " + QString::fromUtf8(fieldUnit(sys.fieldType)),
                        d.angularSpots ? "Полихроматический RMS, угл. мин" : "Полихроматический RMS, мкм");
        QPolygonF line;
        for (const size_t i : order) {
            const auto& spot = d.spots[i];
            const bool valid = (!spot.traceFailed() || !warning.isEmpty()) && std::isfinite(spot.rms);
            p.setPen(QPen(colors[0], lineWidth));
            p.setBrush(colors[0]);
            if (!valid) {
                p.drawPolyline(line);
                line.clear();
            }
            const auto point = map(coordinate(i), valid ? spot.rms * scale : limit*.07);
            if (valid) {
                line << point;
                p.drawEllipse(point, markerRadius+1, markerRadius+1);
            }
            if (!valid || spot.traceFailed() || spot.samples.size() < spot.launched) {
                p.setPen(valid ? QColor("#735000") : QColor("#962719"));
                p.drawText(point + QPointF(6, -6), QString("%1%2/%3")
                           .arg(valid ? (spot.traceFailed() ? "Недостоверно · " : "") : "Ошибка · ").arg(spot.samples.size()).arg(spot.launched));
            }
        }
        p.setPen(QPen(colors[0], lineWidth));
        p.drawPolyline(line);
    } else if (view == View::DetectorProfile) {
        if (!d.scene || d.detectorStats.empty()) {
            p.drawText(area, Qt::AlignCenter, "Запустите трассировку для расчёта профилей");
            return;
        }
        size_t index = std::min(size_t(d.detector), d.detectorStats.size() - 1);
        const auto& s = d.detectorStats[index];
        const auto& dt = d.scene->detectors.at(index);
        const auto& object = d.project.scene.objects.at(dt.objectIndex);
        double limit = std::max(object.size.x, object.size.y) / 2;
        double peak = 0;
        for (double v : s.marginalX) peak = std::max(peak, v);
        for (double v : s.marginalY) peak = std::max(peak, v);
        auto map = axes(-limit, limit, 0, std::max(1e-12, peak * 1.1),
                        "Координата X / Y, мм", "Мощность по координате, Вт/мм");
        p.save();
        p.setClipRect(area);
        for (int axis = 0; axis < 2; ++axis) {
            const auto& positions = axis ? s.y : s.x;
            const auto& values = axis ? s.marginalY : s.marginalX;
            QPolygonF line;
            for (size_t i = 0; i < positions.size(); ++i) line << map(positions[i], values[i]);
            p.setPen(QPen(colors[axis], 1.8));
            p.drawPolyline(line);
            for (auto point : line) p.drawEllipse(point, 1.5, 1.5);
        }
        p.restore();
        QFont small = font(); small.setPixelSize(11); p.setFont(small);
        for (int axis = 0; axis < 2; ++axis) {
            const double x = area.left() + axis * 90;
            p.setPen(QPen(colors[axis], 2));
            p.drawLine(QPointF(x, 66), QPointF(x + 20, 66));
            p.setPen(QColor("#637b8e"));
            p.drawText(QRectF(x + 26, 58, 50, 16), axis ? "Ось Y" : "Ось X");
        }
        const double left = area.right() + 24;
        p.setPen(QColor("#245f99"));
        p.drawText(QRectF(left, area.top(), 270, 35), Qt::TextWordWrap,
                   QString::fromStdString(object.name));
        auto number = [&](double value, QString unit = " мм") {
            return s.hasPower ? QString::number(value, 'g', 5) + unit : QString("—");
        };
        const QStringList labels{"Мощность", "Доля от источников", "Центр X / Y, мм", "RMS X / Y, мм",
                                 "RMS радиуса, мм", "R50 / R80, мм", "CV всей площади"};
        const QStringList values{
            QString::number(s.power, 'g', 6) + " Вт",
            d.scene->launchedPower > 0 ? QString::number(100 * s.power / d.scene->launchedPower, 'f', 2) + " %" : "—",
            number(s.centroid.x, "") + " / " + number(s.centroid.y, ""),
            number(s.rmsX, "") + " / " + number(s.rmsY, ""), number(s.rmsRadius, ""),
            number(s.radius50, "") + " / " + number(s.radius80, ""),
            number(100 * s.coefficientOfVariation, " %")};
        double y = area.top() + 30;
        const double spacing = std::max(20., std::min(32., (height() - y - 63) / labels.size()));
        for (int i = 0; i < labels.size(); ++i) {
            p.setPen(QColor("#75889c"));
            p.drawText(QRectF(left, y, 124, 22), Qt::AlignVCenter | Qt::TextWordWrap, labels[i]);
            p.setPen(QColor("#20364d"));
            p.drawText(QRectF(left + 129, y, 145, 22), Qt::AlignVCenter, values[i]);
            y += spacing;
        }
        p.setPen(QColor("#637b8e"));
        p.drawText(QRectF(58, height() - 60, width() - 85, 30), Qt::TextWordWrap,
                   "Профили интегрированы по другой координате. Моменты и радиусы — по центрам ячеек." +
                       QString(d.scene->cancelled ? " Частичный расчёт." : ""));
    } else if (int(view) >= 10 && int(view) <= 13) {
        auto& curve = d.curves[int(view) - 10];
        if (curve.x.empty()) {
            p.drawText(area, Qt::AlignCenter, "Анализ неприменим к этой системе");
            return;
        }
        double xmin = *std::min_element(curve.x.begin(), curve.x.end()),
               xmax = *std::max_element(curve.x.begin(), curve.x.end()), ymin = 1e100,
               ymax = -1e100;
        for (auto& row : curve.y)
            for (double v : row)
                if (std::isfinite(v)) {
                    ymin = std::min(ymin, v);
                    ymax = std::max(ymax, v);
                }
        if (ymin == 1e100) {
            p.drawText(area, Qt::AlignCenter, "Недостаточно прошедших лучей");
            return;
        }
        double padding = std::max(1e-3, (ymax - ymin) * .1);
        QString xl, yl;
        if (view == View::Longitudinal) {
            xl = "Нормированная высота зрачка";
            yl = "Продольная аберрация, мм · цвет по длине волны";
        } else if (view == View::FieldCurvature) {
            xl = sys.fieldType == FieldType::Angle ? "Угол поля, °" : sys.fieldType == FieldType::ObjectHeight ? "Высота объекта, мм" : "Параксиальная высота изображения, мм";
            yl = "Положение фокуса относительно изображения, мм · T / S";
        } else if (view == View::ChromaticFocus) {
            xl = "Длина волны, нм";
            yl = "Сдвиг параксиального фокуса от первичной волны, мм";
        } else {
            xl = "Частота, пар линий/мм";
            yl = "Геометрическая полихроматическая MTF · X / Y";
            ymin = 0;
            ymax = 1;
            padding = 0;
        }
        auto map = axes(xmin, xmax, ymin - padding, ymax + padding, xl, yl);
        p.save();p.setClipRect(area);
        for (size_t j = 0; j < curve.y.size(); ++j) {
            p.setPen(QPen(colors[j % 5], 1.6));
            QPolygonF line;
            for (size_t i = 0; i < curve.x.size(); ++i) {
                if (std::isfinite(curve.y[j][i]))
                    line << map(curve.x[i], curve.y[j][i]);
                else {
                    p.drawPolyline(line);
                    line.clear();
                }
            }
            p.drawPolyline(line);
        }
        p.restore();
    } else if (view == View::Scene) {
        const auto& scene = d.project.scene;
        double extent = 30;
        for (const auto& o : scene.objects)
            extent = std::max(extent, o.pose.position.norm() + o.size.norm() / 2);
        for (const auto& s : scene.sources)
            extent = std::max(extent, s.pose.position.norm());
        double scale = std::min(area.width(), area.height()) / (2.3 * extent) * zoom;
        auto project = [&](Vec3 v) {
            double a = yaw * deg, b = pitch * deg;
            double x = cos(a) * v.x - sin(a) * v.y, y = sin(a) * v.x + cos(a) * v.y;
            return QPointF(area.center().x() + x * scale,
                           area.center().y() - (cos(b) * v.z - sin(b) * y) * scale);
        };
        p.save();
        p.setClipRect(area);
        p.setPen(QPen(QColor("#e3edf5"), 1));
        const double gridStep=plotScale::step(extent/(5*zoom));
        const double edge=6*gridStep;
        if (grid) for (int i=-6; i<=6; ++i) {
            const double pos=i*gridStep;
            p.drawLine(project({pos,-edge,0}),project({pos,edge,0}));
            p.drawLine(project({-edge,pos,0}),project({edge,pos,0}));
        }
        p.setPen(QColor("#637b8e"));
        p.drawText(project({0,0,0})+QPointF(4,14),"0");
        p.drawEllipse(project({0,0,0}),2,2);
        p.drawText(area.bottomLeft()+QPointF(8,-8),QString("Шаг сетки: %1 мм").arg(gridStep));
        for (size_t i = 0; i < scene.objects.size(); ++i) {
            const auto& o = scene.objects[i];
            targets.push_back(project(o.pose.position));
            if (d.hidden.contains(int(i)))
                continue;
            QColor color = int(i) == d.selected             ? QColor("#e49a3c")
                           : o.kind == ObjectKind::Detector ? QColor("#68a14f")
                                                            : QColor("#568ab1");
            p.setPen(QPen(color, 1.3));
            auto ring = [&](double z, double radius) {
                QPolygonF poly;
                for (int j = 0; j <= 60; ++j) {
                    double a = 2 * pi * j / 60;
                    poly << project(o.pose.world({radius * cos(a), radius * sin(a), z}));
                }
                p.drawPolyline(poly);
            };
            if (o.kind == ObjectKind::Sphere) {
                for (int axis = 0; axis < 3; ++axis) {
                    QPolygonF poly;
                    for (int j = 0; j <= 60; ++j) {
                        double a = 2 * pi * j / 60, r = o.size.x / 2;
                        Vec3 point = axis == 0   ? Vec3{r * cos(a), r * sin(a), 0}
                                     : axis == 1 ? Vec3{r * cos(a), 0, r * sin(a)}
                                                 : Vec3{0, r * cos(a), r * sin(a)};
                        poly << project(o.pose.world(point));
                    }
                    p.drawPolyline(poly);
                }
            } else if (o.kind == ObjectKind::Lens) {
                Surface front, back;
                front.radius = o.radius1;
                back.radius = o.radius2;
                double r = o.size.x / 2;
                ring(-o.size.z / 2 + sag(front, r, 0), r);
                ring(o.size.z / 2 + sag(back, r, 0), r);
                for (int meridian = 0; meridian < 2; ++meridian) {
                    QPolygonF silhouette;
                    for (int side = 0; side < 2; ++side)
                        for (int j = 0; j <= 60; ++j) {
                            double h = (2. * (side ? 60 - j : j) / 60 - 1) * r,
                                   x = meridian ? 0 : h, y = meridian ? h : 0;
                            silhouette
                                << project(o.pose.world({x, y,
                                                         (side ? o.size.z / 2 : -o.size.z / 2) +
                                                             sag(side ? back : front, x, y)}));
                        }
                    p.setBrush(QColor(114, 175, 214, 55));
                    p.drawPolygon(silhouette);
                    p.setBrush(Qt::NoBrush);
                }
                for (int meridian = 0; meridian < 2; ++meridian)
                    for (int side = 0; side < 2; ++side) {
                        QPolygonF poly;
                        for (int j = 0; j <= 60; ++j) {
                            double h = (2. * j / 60 - 1) * r, x = meridian ? 0 : h,
                                   y = meridian ? h : 0;
                            poly << project(o.pose.world({x, y,
                                                          (side ? o.size.z / 2 : -o.size.z / 2) +
                                                              sag(side ? back : front, x, y)}));
                        }
                        p.drawPolyline(poly);
                    }
            } else if (o.kind == ObjectKind::Prism) {
                auto vertices = prismVertices(o.size);
                for (auto face : prismFaces) {
                    QPolygonF polygon;
                    for (int vertex : face)
                        polygon << project(o.pose.world(vertices[vertex]));
                    p.setBrush(QColor(color.red(), color.green(), color.blue(), 28));
                    p.drawPolygon(polygon);
                }
                p.setBrush(Qt::NoBrush);
            } else if (o.kind == ObjectKind::Cylinder) {
                ring(-o.size.z / 2, o.size.x / 2);
                ring(o.size.z / 2, o.size.x / 2);
                for (int j = 0; j < 4; ++j) {
                    double a = j * pi / 2;
                    p.drawLine(project(o.pose.world(
                                   {o.size.x / 2 * cos(a), o.size.x / 2 * sin(a), -o.size.z / 2})),
                               project(o.pose.world(
                                   {o.size.x / 2 * cos(a), o.size.x / 2 * sin(a), o.size.z / 2})));
                }
            } else {
                std::vector<Vec3> corners;
                for (double z : {-o.size.z / 2, o.size.z / 2})
                    for (Vec3 xy :
                         {Vec3{-o.size.x / 2, -o.size.y / 2, 0},
                          Vec3{o.size.x / 2, -o.size.y / 2, 0}, Vec3{o.size.x / 2, o.size.y / 2, 0},
                          Vec3{-o.size.x / 2, o.size.y / 2, 0}})
                        corners.push_back(o.pose.world({xy.x, xy.y, z}));
                QPolygonF poly;
                for (int k = 0; k < 4; ++k)
                    poly << project(corners[k]);
                p.setBrush(QColor(color.red(), color.green(), color.blue(),
                                  o.interaction == Interaction::Absorb ? 25 : 40));
                p.drawPolygon(poly);
                p.setBrush(Qt::NoBrush);
                for (int k = 0; k < 4; ++k) {
                    p.drawLine(project(corners[k]), project(corners[(k + 1) % 4]));
                    p.drawLine(project(corners[k + 4]), project(corners[(k + 1) % 4 + 4]));
                    p.drawLine(project(corners[k]), project(corners[k + 4]));
                }
            }
            QFont label = font();
            label.setPixelSize(11);
            p.setFont(label);
            p.setPen(o.kind == ObjectKind::Detector ? QColor("#68a14f") : QColor("#7e91a2"));
            p.drawText(project(o.pose.position) + QPointF(18, -8), QString::fromStdString(o.name));
        }
        if (d.scene) {
            const QColor rayColors[] = {QColor("#2478ce"), QColor("#d99538"), QColor("#bc635a")};
            for (size_t j = 0; j < std::min(d.displayRays, d.scene->paths.size()); ++j) {
                const auto& path = d.scene->paths[j];
                for (size_t k = 1; k < path.size(); ++k) {
                    unsigned char kind =
                        j < d.scene->pathKinds.size() && k - 1 < d.scene->pathKinds[j].size()
                            ? d.scene->pathKinds[j][k - 1]
                            : 0;
                    p.setPen(QPen(rayColors[std::min(2, int(kind))], .8));
                    p.drawLine(project(path[k - 1]), project(path[k]));
                }
            }
        }
        p.setPen(QPen(QColor("#edab32"), 2));
        p.setBrush(QColor("#ffc966"));
        QSet<int> labelled;
        for (size_t index = 0; index < scene.sources.size(); ++index) {
            if (labelled.contains(int(index)))
                continue;
            const auto& source = scene.sources[index];
            QStringList wavelengths;
            int count = 0;
            for (size_t other = index; other < scene.sources.size(); ++other)
                if ((source.pose.position - scene.sources[other].pose.position).norm2() < 1e-10) {
                    labelled.insert(int(other));
                    ++count;
                    auto wavelength =
                        QString::number(scene.sources[other].wavelength * 1000, 'f', 1);
                    if (!wavelengths.contains(wavelength))
                        wavelengths << wavelength;
                }
            auto point = project(source.pose.position);
            p.drawEllipse(point, 5, 5);
            if (count == 1)
                p.drawText(point + QPointF(-25, 19), QString::fromStdString(source.name));
            else
                p.drawText(
                    QRectF(point.x() - 300, point.y() + 15, 285, 32),
                    Qt::AlignRight | Qt::TextWordWrap,
                    QString("Источников: %1 · %2 нм").arg(count).arg(wavelengths.join(" / ")));
        }
        p.restore();
        if (officePresentation) {
            p.setPen(QColor("#d0deec"));
            p.drawRect(area);
            QRectF legend(area.left() + 14, area.top() + 14, 190, 75);
            p.setBrush(Qt::white);
            p.drawRoundedRect(legend, 2, 2);
            QFont f = font();
            f.setPixelSize(11);
            f.setBold(true);
            p.setFont(f);
            p.setPen(QColor("#20364d"));
            p.drawText(legend.adjusted(10, 6, -4, -4), "Отображение лучей");
            const QStringList labels = {"прямые от источника", "после отражения",
                                        "после рассеяния"};
            const QColor c[] = {QColor("#2478ce"), QColor("#d99538"), QColor("#bc635a")};
            f.setPixelSize(10);
            f.setBold(false);
            p.setFont(f);
            for (int i = 0; i < 3; ++i) {
                double y = legend.top() + 31 + i * 13;
                p.setPen(QPen(c[i], 1.5));
                p.drawLine(QPointF(legend.left() + 10, y), QPointF(legend.left() + 30, y));
                p.setPen(QColor("#7a8b9a"));
                p.drawText(QRectF(legend.left() + 37, y - 7, 145, 14), labels[i]);
            }
            f.setPixelSize(8);
            p.setFont(f);
            QPointF o(width() - 94, 50);
            QPolygonF top, left, right;
            top << o + QPointF(34, 0) << o + QPointF(66, 18) << o + QPointF(34, 36)
                << o + QPointF(2, 18);
            left << o + QPointF(2, 18) << o + QPointF(34, 36) << o + QPointF(34, 68)
                 << o + QPointF(2, 50);
            right << o + QPointF(34, 36) << o + QPointF(66, 18) << o + QPointF(66, 50)
                  << o + QPointF(34, 68);
            p.setPen(QColor("#98acbd"));
            p.setBrush(QColor("#f3f7fb"));
            p.drawPolygon(top);
            p.setBrush(QColor("#e8eff5"));
            p.drawPolygon(left);
            p.setBrush(QColor("#f7fafd"));
            p.drawPolygon(right);
            p.setPen(QColor("#7e91a2"));
            p.drawText(QRectF(o.x() + 7, o.y() + 12, 54, 17), Qt::AlignCenter, "Сверху");
            p.drawText(QRectF(o.x() + 3, o.y() + 37, 31, 15), Qt::AlignCenter, "Слева");
            p.drawText(QRectF(o.x() + 33, o.y() + 37, 34, 15), Qt::AlignCenter, "Спереди");
        }
    }
}
