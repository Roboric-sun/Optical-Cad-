#pragma once
#include "project.hpp"
#include <QDialog>
class QCheckBox; class QComboBox;class QDoubleSpinBox;class QLineEdit;
class ShapeEditor:public QDialog {
public:
 ShapeEditor(const Project&,size_t surface,QWidget* parent=nullptr);
 optics::Surface surface()const;
private:
 Project project_;size_t index_;
 std::array<QLineEdit*,7> xy_;
 std::array<QLineEdit*,10> even_;
 QCheckBox* clipDiameter_;
     QComboBox *profile_,*aperture_,*interaction_,*poseOrder_;
    QCheckBox* enabled_;
    QDoubleSpinBox *focal_,*radiusX_,*conicX_,*conic_;
 QDoubleSpinBox *radius_,*rotation_,*semi_,*x_,*y_,*obscuration_,*clearRadius_;
};
