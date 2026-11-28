#pragma once

#include "project.hpp"

class QWidget;
bool editThermalStudy(QWidget* parent, const Project&, std::optional<optics::ThermalStudy>& result);
std::optional<Project> editThermalGeometry(QWidget* parent, const Project&);
