#include "window.hpp"
#include "automation.hpp"
#include "shape_editor.hpp"
#include "analysis_window.hpp"
#include "ready_results.hpp"
#include <QApplication>
#include <QAction>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QJsonDocument>
#include <QJsonArray>
#include <QLabel>
#include <QMessageBox>
#include <QCheckBox>
#include <QItemSelectionModel>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QTest>
#include <iostream>
using namespace optics;
int main(int argc,char** argv){
    QApplication app(argc,argv);size_t checks=0;
    auto check=[&](bool ok,const char* label){++checks;if(!ok)throw std::runtime_error(label);};
    auto near=[&](double a,double b,double tolerance,const char* label){check(std::isfinite(a)&&std::abs(a-b)<tolerance,label);};
    try {
        Catalog cat;
        auto mirror=SequentialSystem::demo();mirror.surfaces.resize(1);mirror.fields={{0,0,1}};
        auto& m=mirror.surfaces[0];m.kind=SurfaceKind::Mirror;m.material="AIR";m.radius=-200;m.conic=-1;m.thickness=-100;
        near(autofocusAllFields(mirror,cat,9),-100,1e-8,"All-fields parabolic mirror focuses at -100 mm");
        check(!requiresFormalGeometry(mirror),"A physical reflected signed gap is not mislabeled as impossible");
        near(paraxial(mirror,cat,.55).efl,100,1e-10,"Mirror EFL matches analytic R/2 magnitude");
        for(int criterion:{0,1,2}){auto test=mirror;focusByCriterion(test,cat,criterion);near(test.surfaces.back().thickness,-100,1e-5,"All three focus criteria recover analytic parabola focus");}
        SequentialSystem signedGaps;Surface a,b;a.kind=b.kind=SurfaceKind::Stop;a.thickness=-5;b.thickness=20;a.semiDiameter=b.semiDiameter=4;
        signedGaps.surfaces={a,b};signedGaps.fields={{0,0,1}};signedGaps.pupilDiameter=2;
        check(signedGaps.validate(cat).empty(),"Negative intermediate gap validates");
        auto ray=trace(signedGaps,cat,{{0,1,-10},{0,0,1},.55});
        check(ray.status==TraceStatus::Complete,"Negative intermediate interval is actually traced");
        near(ray.points.at(2).z,-5,1e-10,"Sequential ray visits specified negative-Z surface");
        near(ray.opl,5,1e-10,"Mathematical backtracking uses signed OPL");
        near(ray.image.z,15,1e-10,"Ray reaches actual final image after negative interval");
        check(requiresFormalGeometry(signedGaps),"Nonphysical order carries a formal-solution flag");
        signedGaps.surfaces[0].thickness=5;signedGaps.surfaces[1].semiDiameter=.5;
        auto clipped=trace(signedGaps,cat,{{0,1,-10},{0,0,1},.55});
        check(clipped.status==TraceStatus::Vignetted && clipped.failedSurface==1,"Clipped ray identifies actual aperture");
        check(clipped.surfaceIndices.size()==2 && clipped.points.size()==3,"Stopped ray retains its last contact point");
        near(clipped.points.back().z,5,1e-12,"Edge ray is drawn to stop surface, not preceding surface");
        Surface bi;bi.profile=SurfaceProfile::Biconic;bi.radiusX=50;bi.radius=100;bi.conicX=-.5;bi.conic=-1;
        const double expected=(1./50+4./100)/(1+std::sqrt(1-.5/2500));
        near(sag(bi,1,2),expected,1e-12,"Biconic sag matches explicit Cartesian formula");
        const auto normal=surfaceNormal(bi,1,2);const double h=1e-5;
        near(-normal.x/normal.z,(sag(bi,1+h,2)-sag(bi,1-h,2))/(2*h),1e-10,"Biconic X normal matches independent finite difference");
        near(-normal.y/normal.z,(sag(bi,1,2+h)-sag(bi,1,2-h))/(2*h),1e-10,"Biconic Y normal matches independent finite difference");
        const auto hit=intersectSurface(bi,{},{{1,2,-10},{0,0,1},.55});check(bool(hit),"Biconic ray intersection exists");near(hit->point.z,expected,1e-8,"Biconic intersection matches analytic sag");
        auto disabled=signedGaps;disabled.surfaces[0].kind=SurfaceKind::Mirror;disabled.surfaces[0].enabled=false;disabled.stop=1;disabled.surfaces[1].semiDiameter=4;
        auto bypass=trace(disabled,cat,{{0,1,-10},{0,0,1},.55});
        check(bypass.status==TraceStatus::Complete && bypass.surfaceIndices.size()==1,"Excluded mirror has no interaction or aperture");
        near(bypass.image.z,25,1e-10,"Excluded surface retains its spacing");near(bypass.exitDirection.z,1,1e-12,"Excluded mirror cannot reflect the ray");
        auto pose=disabled;pose.surfaces[0].kind=SurfaceKind::Stop;pose.surfaces[0].enabled=true;pose.surfaces[0].decenter={1,0,0};pose.surfaces[0].tilt={0,0,90};
        near(sequentialFrames(pose).surfaces[0].position.x,1,1e-12,"Translate then tilt keeps translation in parent axes");
        pose.surfaces[0].poseOrder=CoordinateOrder::TiltThenTranslate;
        near(sequentialFrames(pose).surfaces[0].position.y,1,1e-12,"Tilt then translate rotates translation into local axes");
        Project persisted;persisted.system.surfaces[0].profile=SurfaceProfile::Biconic;persisted.system.surfaces[0].radiusX=70;persisted.system.surfaces[0].conicX=-1;
        persisted.system.surfaces[1].enabled=false;persisted.system.surfaces[0].poseOrder=CoordinateOrder::TiltThenTranslate;
        persisted.system.objectSemiDiameter=10;persisted.system.imageSemiDiameter=20;persisted.system.formalGeometry=true;
        auto saved=serializeProject(persisted);auto restored=deserializeProject(saved);
        check(serializeProject(restored)==saved,"New surface and sequence states survive exact roundtrip");
        auto downgraded=QJsonDocument::fromJson(saved).object();downgraded["version"]=19;
        bool rejected=false;try{deserializeProject(QJsonDocument(downgraded).toJson());}catch(const std::exception&){rejected=true;}check(rejected,"Format downgrade cannot silently drop new fields");
        auto linked=SequentialSystem::demo();ParameterSolve rule;rule.parameter=SolveParameter::Thickness;rule.surface=1;rule.reference=0;rule.scale=.1;rule.offset=2;rule.sourceParameter=0;linked.solves={rule};
        applySolves(linked,cat);near(linked.surfaces[1].thickness,7,1e-12,"Thickness pickup can read another surface radius");
        ParameterSolve cycle;cycle.surface=0;cycle.reference=1;cycle.sourceParameter=1;linked.solves.push_back(cycle);
        rejected=false;try{applySolves(linked,cat);}catch(const std::exception&){rejected=true;}check(rejected,"Cross-parameter dependency cycle is rejected");
        Project cross;cross.system.solves={rule};auto crossRestored=deserializeProject(serializeProject(cross));check(crossRestored.system.solves[0].sourceParameter==0,"Cross-parameter pickup survives file roundtrip");
        auto defocused=SequentialSystem::demo();defocused.fields={{0,0,1}};defocused.pupilDiameter=2;defocused.pupilGrid=9;defocused.surfaces.back().thickness+=5;
        const double waveBefore=wavefront(defocused,cat,{},9).rms;focusByCriterion(defocused,cat,2);
        check(wavefront(defocused,cat,{},9).rms<waveBefore,"Wavefront search improves a defocused refracting lens");
        Project formal;formal.system=signedGaps;formal.system.surfaces[0].thickness=-5;
        const auto formalResult=executeRequest({{"operation","analyze"},{"project",QJsonDocument::fromJson(serializeProject(formal)).object()}});
        check(formalResult["formal_solution"].toBool() && !formalResult["physical_valid"].toBool(true),"JSON analysis labels physically unreliable formal results");
        Project origin;origin.workspace["globalOriginSurface"]=1;
        const auto originResult=executeRequest({{"operation","analyze"},{"project",QJsonDocument::fromJson(serializeProject(origin)).object()}});
        near(originResult["image_z_mm"].toDouble(),46.7,1e-10,"JSON coordinates use the selected reporting origin");
        Project stopped;stopped.system=signedGaps;
        // Explicit QJsonValue avoids single-element QJsonArray copy/list ambiguity on Qt 6.8/MSVC.
        QJsonArray stoppedPupils;
        stoppedPupils.append(QJsonValue(QJsonArray{0.0,1.0}));
        const auto stoppedResult=executeRequest({{"operation","trace_rays"},{"project",QJsonDocument::fromJson(serializeProject(stopped)).object()},{"options",QJsonObject{{"respect_apertures",true},{"pupils",stoppedPupils}}}});
        const auto stoppedRay=stoppedResult["rays"].toArray().at(0).toObject();
        check(!stoppedRay["complete"].toBool() && !stoppedRay.contains("image_mm"),"JSON stopped ray has no fictitious image point");
        Window w;w.show();QTest::qWait(150);readyResults(w);
        QString modalError;QTimer guard;guard.setInterval(50);QObject::connect(&guard,&QTimer::timeout,[&]{if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())){modalError=box->text();box->accept();}});guard.start();
        auto* table=w.findChild<QTableWidget*>("surfaceTable");table->setFocus();table->setCurrentCell(1,1);table->selectRow(1);
        const auto initial=serializeProject(w.project());
        QTest::keyClick(table,Qt::Key_C,Qt::ControlModifier);QTest::keyClick(table,Qt::Key_V,Qt::ControlModifier);
        check(modalError.isEmpty(),qPrintable(modalError));check(w.project().system.surfaces.size()==3,"Actual Ctrl+C/V inserts copied surface");
        table->clearSelection();table->setCurrentCell(2,1);table->selectRow(2);QTest::keyClick(table,Qt::Key_Down,Qt::ControlModifier);
        check(w.project().system.surfaces[2].name==w.project().system.surfaces[0].name,"Ctrl+Down moves copied row");
        table->clearSelection();table->setCurrentCell(3,1);table->selectRow(3);QTest::keyClick(table,Qt::Key_Delete);
        check(w.project().system.surfaces.size()==2,"Delete removes selected row");
        w.findChild<QAction*>("undoAction")->trigger();check(w.project().system.surfaces.size()==3,"Undo restores deleted row");
        w.setProject(Project{});table->item(0,6)->setText("20");table->item(3,6)->setText("30");
        near(w.project().system.objectSemiDiameter,20,1e-12,"Object semi-diameter is editable");near(w.project().system.imageSemiDiameter,30,1e-12,"Image semi-diameter is editable");
        w.setProject(Project{});table->item(1,4)->setText("-2");readyResults(w);
        check(!QApplication::activeModalWidget(),"Negative spacing warning is nonmodal");
        check(w.findChild<QPlainTextEdit*>("dataMessages")->toPlainText().contains("Строка 1: Толщина"),"Warning names parameter and row");
        w.setProject(Project{});table->setCurrentCell(2,1);w.findChild<QAction*>("globalOriginAction")->trigger();
        near(globalCoordinateOrigin(w.project()).z,5,1e-12,"Selected vertex becomes origin of global coordinate reporting");
        const auto snapshot=readyResults(w);PlotWidget plot(View::Layout);plot.resize(900,600);plot.setData(snapshot);plot.show();plot.grab();
        auto axis=plot.axisViews().front();near((axis.xmax-axis.xmin)/axis.rect.width(),(axis.ymax-axis.ymin)/axis.rect.height(),1e-12,"Layout has equal mm per pixel on both axes");
        QString coordinateText;QObject::connect(&plot,&PlotWidget::cursorPosition,[&](QString text){coordinateText=text;});
        QMouseEvent cursorMove(QEvent::MouseMove,axis.rect.center(),axis.rect.center(),Qt::NoButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(&plot,&cursorMove);check(coordinateText.contains("мм"),"Cursor readout carries coordinate units");
        const auto at=axis.rect.center();QMouseEvent press(QEvent::MouseButtonPress,at,at,Qt::MiddleButton,Qt::MiddleButton,Qt::NoModifier);QApplication::sendEvent(&plot,&press);
        QMouseEvent move(QEvent::MouseMove,at+QPointF(40,20),at+QPointF(40,20),Qt::NoButton,Qt::MiddleButton,Qt::NoModifier);QApplication::sendEvent(&plot,&move);plot.grab();
        const auto shifted=plot.axisViews().front();near(shifted.xmax-shifted.xmin,axis.xmax-axis.xmin,1e-12,"Dragging preserves magnification");check(shifted.xmin!=axis.xmin,"Dragging actually pans layout");
        auto* scroll=w.findChild<QScrollArea*>("ribbonScroll");w.resize(1100,720);QTest::qWait(100);
        const auto ribbonDiagnostic=QString("Minimum-size ribbon fits without scrolling: viewport=%1 widget=%2 minimum=%3 scrollMaximum=%4")
            .arg(scroll->viewport()->width()).arg(scroll->widget()->width()).arg(scroll->widget()->minimumSizeHint().width()).arg(scroll->horizontalScrollBar()->maximum());
        check(scroll->horizontalScrollBarPolicy()==Qt::ScrollBarAlwaysOff && scroll->horizontalScrollBar()->maximum()==0,qPrintable(ribbonDiagnostic));
        for(int projection:{0,1}){AnalysisWindow independent(View::Layout);independent.refresh(w.project(),snapshot,1);auto* combo=independent.findChild<QComboBox*>("independentProjection");combo->setCurrentIndex(projection);check(independent.plot()->layoutProjection==projection,"Independent window owns its projection");}
        ShapeEditor ideal(Project{},0);ideal.findChild<QComboBox*>("surfaceInteraction")->setCurrentIndex(3);
        near(ideal.surface().idealFocalLength,100,1e-12,"Paraxial editor creates its displayed default focal length");
        ShapeEditor excluded(Project{},1);excluded.findChild<QCheckBox*>("surfaceEnabled")->setChecked(false);check(!excluded.surface().enabled,"Surface participation is independently editable");
        w.setProject(Project{});qobject_cast<QComboBox*>(table->cellWidget(1,2))->setCurrentIndex(4);
        check(w.project().system.surfaces[0].profile==SurfaceProfile::Biconic,"Biconic is discoverable in main surface selector");
        qobject_cast<QComboBox*>(table->cellWidget(2,2))->setCurrentIndex(6);
        check(w.project().system.surfaces[1].coordinateOnly,"Coordinate break is available from main surface selector");
        Project aperture;aperture.system.fields={{0,0,1}};aperture.system.pupilDiameter=2;w.setProject(aperture);
        const double stopRadius=w.project().system.surfaces[0].semiDiameter;
        w.findChild<QAction*>("autoAperturesAction")->trigger();
        near(w.project().system.surfaces[0].semiDiameter,stopRadius,1e-12,"Automatic aperture sizing retains STOP");
        check(w.project().system.surfaces[1].semiDiameter<2,"Automatic aperture sizing follows actual STOP beam");
        check(!spot(w.project().system,w.project().catalog,{},17).traceFailed(),"Sized aperture does not truncate its sampled STOP beam");
        w.setProject(cross);table->clearSelection();
        for(int row:{1,2})table->selectionModel()->select(table->model()->index(row,1),QItemSelectionModel::Select|QItemSelectionModel::Rows);
        QTest::keyClick(table,Qt::Key_C,Qt::ControlModifier);QTest::keyClick(table,Qt::Key_V,Qt::ControlModifier);
        check(w.project().system.surfaces.size()==4 && w.project().system.solves.size()==2,"Multirow copying includes internal cross-parameter pickup");
        check(w.project().system.solves[1].sourceParameter==0,"Copied pickup retains source parameter kind");
        w.setProject(Project{});table->setCurrentCell(1,3);
        bool correctContext=false;QTimer::singleShot(0,[&]{if(auto* menu=qobject_cast<QMenu*>(QApplication::activePopupWidget())){int solves=0;for(auto* a:menu->actions())if(a->text().startsWith("Связь радиуса") || a->text().startsWith("Расчёт толщины"))++solves;correctContext=solves==1;menu->close();}});
        table->customContextMenuRequested(table->visualItemRect(table->item(1,3)).center());check(correctContext,"Right-click offers solver for clicked cell only");
        auto state=readyResults(w);AnalysisWindow first(View::Layout),second(View::Layout);
        first.refresh(w.project(),state,1);second.refresh(w.project(),state,1);
        first.findChild<QComboBox*>("independentProjection")->setCurrentIndex(1);
        check(first.plot()->layoutProjection==1 && second.plot()->layoutProjection==0,"Two simultaneous windows keep distinct projections");
        first.refresh(w.project(),state,2);check(first.plot()->layoutProjection==1,"Recalculation preserves independent projection");
        w.grab().save(QDir::temp().filePath("opticalcad-sedov-sarus-final.png"));
        check(modalError.isEmpty(),qPrintable(modalError));std::cout<<checks<<" Sedov/SARUS numerical, persistence and GUI checks passed\n";
    }catch(const std::exception& e){std::cerr<<"FAILED after "<<checks<<" checks: "<<e.what()<<'\n';return 1;}
}
