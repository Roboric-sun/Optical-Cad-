#include "shape_editor.hpp"
#include "analysis_window.hpp"
#include "coordinate_editor.hpp"
#include "number_input.hpp"
#include "window.hpp"
#include "study_editor.hpp"
#include "thermal_study_editor.hpp"
#include "learning_help.hpp"
#include "office.hpp"
#include "optimization_editor.hpp"
#include "solve_editor.hpp"
#include "field_editor.hpp"
#include "python_console.hpp"
#include "optics/thermal.hpp"
#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QMimeData>
#include <QKeyEvent>
#include <QCloseEvent>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStatusBar>
#include <QStandardPaths>
#include <QPointer>
#include <QFontMetricsF>
#include <QTabBar>
#include <QTableWidget>
#include <QTextEdit>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <QListWidget>
#include <QtConcurrent>
#include <algorithm>
#include <sstream>

using namespace optics;
static QString str(const std::string& v) {
    return QString::fromStdString(v);
}
static QString num(double v) {
    return QString::number(v, 'g', 10);
}
static const QStringList surfaceKinds = {"Standard — стандартная", "Зеркальная", "Диафрагма", "Paraxial — идеальная линза", "Biconic — биконическая", "Polynomial — XY полином", "Coordinate break — разрыв координат"};
static const QStringList objectKinds = {"Линза",   "Зеркало",  "Сфера", "Тело",
                                        "Цилиндр", "Детектор", "Призма"};
static const QStringList interactions = {"Преломление", "Поглощение", "Отражение", "Рассеяние"};
static const QStringList shapes = {"Точечный", "Прямоугольный", "Эллиптический"};
static const QStringList distributions = {"Конусное", "Косинусное", "Изотропное"};
static QDoubleSpinBox* spin(double v, double low, double high, int digits = 4) {
    auto* s = new DecimalSpinBox;
    s->setDecimals(digits);
    s->setRange(low, high);
    s->setValue(v);
    return s;
}
static QSpinBox* integerSpin(int value, int lo, int hi) {
    auto* s = new QSpinBox;
    s->setRange(lo, hi);
    s->setValue(value);
    return s;
}
static void configureTable(QTableWidget* t, const QStringList& headers) {
    t->setColumnCount(headers.size());
    t->setHorizontalHeaderLabels(headers);
    t->setAlternatingRowColors(true);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->verticalHeader()->hide();
    t->horizontalHeader()->setDefaultSectionSize(108);
    t->horizontalHeader()->setStretchLastSection(true);
    t->setShowGrid(true);
}
Window::Window(QWidget* parent)
    : QMainWindow(parent), cancel_(std::make_shared<std::atomic<bool>>(false)) {
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    resize(1440, 920);
    setMinimumSize(1100, 720);
    QApplication::setStyle("Fusion");
    setStyleSheet(officeStyle());
    lastProjectDirectory_ = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    setWindowTitle("Optical CAD — Оптический модуль — " + str(project_.system.name));
    setDockNestingEnabled(true);
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    auto* file = new QMenu("Файл", this);
    auto* examples = new QAction("Открыть пример…", this); examples->setObjectName("examplesAction");
    connect(examples,&QAction::triggered,this,[this]{openExamples();});
    file->addAction(examples);
    auto* edit = new QMenu("Правка", this);
    auto* viewMenu = new QMenu("Рабочая область", this);
    auto* help = new QMenu("Справка", this);
    auto action = [&](QMenu* menu, QString text, QKeySequence shortcut, std::function<void()> fn) {
        auto* a = menu->addAction(text);
        a->setShortcut(shortcut);
        addAction(a);
        connect(a, &QAction::triggered, this, std::move(fn));
        return a;
    };
    action(file, "Новый проект", QKeySequence::New, [this] {
        if (!mayDiscard())
            return;
        setProject(Project{});
        path_.clear();
    });
    action(file, "Открыть…", QKeySequence::Open, [this] { open(); })->setObjectName("openAction");
    action(file, "Сохранить", QKeySequence::Save, [this] { save(); })->setObjectName("saveAction");
    action(file, "Сохранить как…", QKeySequence::SaveAs, [this] { save(true); })->setObjectName("saveAsAction");
    file->addSeparator();
    action(file, "Выгрузить анализ в CSV…", {}, [this] { exportCSV(); });
    action(file, "Импорт Geopter JSON…", {}, [this] {
        if (!mayDiscard())
            return;
        auto path = QFileDialog::getOpenFileName(this, "Импорт Geopter", lastProjectDirectory_, "Geopter (*.json)");
        if (path.isEmpty())
            return;
        try {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly) || file.size() > 32 * 1024 * 1024)
                throw std::invalid_argument("Невозможно прочитать файл");
            auto p = importGeopter(file.readAll(), project_.catalog);
            setProject(std::move(p));
            path_.clear();
            dirty_ = true;
            QMessageBox::information(
                this, "Импорт Geopter",
                "Система загружена. Длины волн переведены из нм в мкм; отсутствующие световые "
                "полудиаметры оценены по оболочке лучей. Материалы nd:Vd используют приближение "
                "Коши. Сохраните результат в .optcad.");
        } catch (const std::exception& e) {
            error(e);
        }
    });
    action(file, "Импорт Zemax ZMX…", {}, [this] {
        if (!mayDiscard()) return;
        const auto path = QFileDialog::getOpenFileName(this, "Импорт Zemax 13", lastProjectDirectory_, "Zemax lens (*.zmx *.ZMX)");
        if (path.isEmpty()) return;
        try {
            QFile input(path);
            if (!input.open(QIODevice::ReadOnly) || input.size() > 32 * 1024 * 1024)
                throw std::runtime_error("Не удалось прочитать ZMX");
            auto imported = importZemax(input.readAll(), project_.catalog);
            imported.workspace["sequentialViews"] = sequentialViewState();
            setProject(std::move(imported));
            lastProjectDirectory_ = QFileInfo(path).absolutePath();
            path_.clear();
            status_->setText("Zemax ZMX: схема импортирована. DIAM задаёт контур; явные апертуры ограничивают лучи.");
            if (project_.system.afocalImageSpace)
                status_->setText("Zemax ZMX: афокальная схема импортирована. Анализы используют выходные углы.");
        } catch (const std::exception& e) { error(e); }
    })->setObjectName("importZemaxAction");
    action(edit, "Отменить", QKeySequence::Undo, [this] { undo(); })->setObjectName("undoAction");
    action(edit, "Повторить", QKeySequence::Redo, [this] { undo(true); })->setObjectName("redoAction");
    auto* analysisMenu = new QMenu("Анализ", this);
    action(analysisMenu, "Одиночный луч…", {}, [this] { rayReport(); });
    action(analysisMenu,"Первый порядок 4×4…",{},[this]{firstOrderReport();})->setObjectName("firstOrderAction");
    action(edit,"Конфигурации системы…",{},[this]{designStudies();})->setObjectName("configurationsAction");
    action(edit,"Допуски и Monte Carlo…",{},[this]{designStudies(true);})->setObjectName("tolerancesAction");
    action(edit,"Подобрать полудиаметры по STOP…",{},[this]{autoApertures();})->setObjectName("autoAperturesAction");
    action(edit,"Начало глобальных координат — выбранная поверхность",{},[this]{if(project_.mode || selected_<0)return;checkpoint();project_.workspace["globalOriginSurface"]=selected_;changed();})->setObjectName("globalOriginAction");
    action(edit,"Сбросить начало глобальных координат",{},[this]{checkpoint();project_.workspace.remove("globalOriginSurface");changed();});
    auto* formal=action(edit,"Формальная геометрия (недостоверный результат)",{},[this]{checkpoint();project_.system.formalGeometry=!project_.system.formalGeometry;changed();});
    formal->setObjectName("formalGeometryAction");formal->setCheckable(true);
    action(edit,"Профиль и апертура поверхности…",{},[this]{surfaceShape();})->setObjectName("shapeAction");
    action(edit, "Тонкоплёночное покрытие…", {}, [this] { editCoating(); });
    action(edit, "Поляризация входного света…", {}, [this] { editPolarization(); });
    action(edit,"Локальные системы координат…",{},[this]{coordinates();})->setObjectName("coordinateAction");
    action(analysisMenu, "Параксиальная трассировка", {}, [this] { paraxialReport(); });
    action(analysisMenu, "Температурный сдвиг фокуса…", {}, [this] {
        if (project_.mode) changeMode(0);
        thermalFocusReport();
    });
    action(analysisMenu, "Термоконфигурации…", {}, [this] {
        if (project_.mode) changeMode(0);
        thermalConfigurations();
    })->setObjectName("thermalConfigurationsAction");
    action(analysisMenu, "Термооптимизация геометрии…", {}, [this] {
        if (project_.mode) changeMode(0);
        thermalGeometryOptimization();
    })->setObjectName("thermalGeometryAction");
    action(analysisMenu, "Описание системы", {}, [this] { prescription(); });
    for (auto v : {View::Layout, View::Spot, View::Fan, View::OPD, View::Wavefront, View::PSF,
                   View::MTF, View::RMS, View::Longitudinal, View::FieldCurvature,
                   View::ChromaticFocus, View::GeometricMTF})
        action(analysisMenu, viewName(v), {}, [this, v] {
            if (project_.mode != 0)
                changeMode(0);
            addView(v);
        });
    action(analysisMenu, "Переключить PSF/MTF: спектр / первичная волна", {}, [this] {
        checkpoint();
        project_.workspace["polychromaticDiffraction"] = !project_.workspace["polychromaticDiffraction"].toBool(false);
        changed(false); recalculate();
        status_->setText(project_.workspace["polychromaticDiffraction"].toBool()
            ? "PSF/MTF: выходной зрачок, весь спектр, общая физическая сетка"
            : "PSF/MTF: прежний FFT входного зрачка, первичная волна");
    })->setObjectName("polychromaticAction");
    action(file, "Экспорт Geopter JSON…", {}, [this] {
        try {
            const auto bytes = exportGeopter(project_);
            const auto path = QFileDialog::getSaveFileName(this, "Экспорт Geopter", {}, "Geopter (*.json)");
            if (path.isEmpty()) return;
            QSaveFile output(path);
            if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
                throw std::runtime_error("Не удалось сохранить Geopter JSON");
            status_->setText("Экспортировано. Связи сохранены в расширении Optical CAD; Geopter его не сохраняет.");
        } catch (const std::exception& e) { error(e); }
    })->setObjectName("exportGeopterAction");
    action(help, "Python-консоль", {}, [this] {
        auto* console = new PythonConsole(project_, [this, revision = revision_](Project p) mutable {
            if (revision != revision_) throw std::runtime_error("Проект изменился — результат скрипта отклонён. Откройте новую консоль.");
            if (serializeProject(p) == serializeProject(project_)) return;
            checkpoint(); project_ = std::move(p); field_ = 0; selected_ = 0; changed();
            changeMode(project_.mode); revision = revision_; recalculate();
        }, this);
        console->setAttribute(Qt::WA_DeleteOnClose); console->show();
    })->setObjectName("pythonConsoleAction");
    action(help, "Возможности и ограничения", {}, [this] {
        QMessageBox::information(
            this, "Optical CAD " OPTICS_RELEASE_LABEL,
            "Собственное C++ ядро · геометрические единицы мм, длины волн мкм, мощность "
            "Вт.\n\nПоследовательный режим: преломление, сферы, коники, асферика A3…A22, "
            "децентрировка, наклон, автофокус, пятно, OPD, волновой фронт, скалярные "
            "монохроматические и полихроматические PSF/MTF, Python-консоль, тангенциальные и сагиттальные ray "
            "fan, настраиваемая оптимизация.\n\nНепоследовательный: примитивы, линза и треугольные призмы, источники, "
            "отражение, преломление, диффузное рассеяние, детекторы и баланс "
            "мощности, профили и статистика пятна.\n\nSTEP/IGES, ОПАЛ, векторная дифракция, смешанная трассировка и интеграция с САРУС "
            "ещё не реализованы. Вложенные и пересекающиеся прозрачные тела не "
            "поддерживаются.\n\nPSF/MTF: прежний FFT входного зрачка или спектральный выходной зрачок. Оба режима "
            "требуют центрированной системы; проверяйте его применимость. Каталожные модели без "
            "температуры/давления. Полное соответствие Geopter пока не подтверждено.");
    });
    action(help, "Как устроена программа — изучаем C++", QKeySequence::HelpContents,
           [this] { showLearningGuide(this); })->setObjectName("learningGuideAction");
    // One Office-style ribbon: title, context tabs, commands, group captions.
    auto* header = new QWidget;
    header->setObjectName("ribbonHeader");
    auto* headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(0);
    auto* titleBar = new OfficeTitleBar(this);
    connect(titleBar->findChild<QToolButton*>("titleSaveButton"), &QToolButton::clicked, this,
            [this] { save(); });
    titleBar->setTitle(windowTitle());
    headerLayout->addWidget(titleBar);
    auto* tabsRow = new QHBoxLayout;
    tabsRow->setContentsMargins(0, 0, 4, 0);
    tabsRow->setSpacing(0);
    auto* fileTab = new QToolButton;
    fileTab->setObjectName("fileTab");
    fileTab->setText("Файл");
    fileTab->setMenu(file);
    fileTab->setPopupMode(QToolButton::InstantPopup);
    file->addSeparator();
    file->addMenu(edit);
    file->addMenu(viewMenu);
    file->addMenu(analysisMenu);
    file->addMenu(help);
    tabsRow->addWidget(fileTab);
    modes_ = new QTabBar;
    modes_->setObjectName("modeTabs");
    modes_->setExpanding(false);
    modes_->setDrawBase(false);
    for (const auto& name :
         {"Последовательный режим", "Непоследовательный режим", "Анализ", "Оптимизация", "Допуски",
          "Библиотеки", "Макросы", "Визуализация", "Управление требованиями"})
        modes_->addTab(name);
    for (int i : {6, 8}) {
        modes_->setTabEnabled(i, false);
        modes_->setTabToolTip(i, "Этот раздел ещё не реализован");
    }
    tabsRow->addWidget(modes_);
    tabsRow->addStretch();
    auto* helpButton = new QToolButton;
    helpButton->setText("?");
    helpButton->setMenu(help);
    helpButton->setPopupMode(QToolButton::InstantPopup);
    helpButton->setToolTip("Справка");
    tabsRow->addWidget(helpButton);
    headerLayout->addLayout(tabsRow);
    auto* scroll = new QScrollArea;
    scroll->setObjectName("ribbonScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFixedHeight(120);
    ribbon_ = new QWidget;
    ribbon_->setObjectName("ribbonContents");
    scroll->setWidget(ribbon_);
    headerLayout->addWidget(scroll);
    setMenuWidget(header);

    views_ = new QTabWidget;
    views_->setObjectName("analysisTabs");
    views_->setMovable(true);
    views_->setTabsClosable(true);
    setCentralWidget(views_);
    connect(views_, &QTabWidget::tabCloseRequested, this, [this](int i) {
        if (views_->widget(i) == editorPage_)
            return;
        if (views_->count() > 1) {
            auto* w = views_->widget(i);
            views_->removeTab(i);
            w->deleteLater();
            rebuildTree();
        }
    });
    plotBar_ = new QToolBar;
    plotBar_->setObjectName("plotToolbar");
    plotBar_->setMovable(false);
    plotBar_->setIconSize({16, 16});
    plotBar_->setFixedHeight(29);
    auto tool = [&](QString icon, QString tip, std::function<void()> fn, QString id = {}) {
        auto* a = plotBar_->addAction(officeIcon(icon), tip);
        a->setObjectName(id);
        connect(a, &QAction::triggered, this, std::move(fn));
        return a;
    };
    tool("undo", "Отменить", [this] { undo(); });
    tool("redo", "Повторить", [this] { undo(true); });
    tool("zoomIn", "Увеличить", [this] {
        if (auto* p = dynamic_cast<PlotWidget*>(views_->currentWidget())) {
            p->setZoom(p->zoom * 1.25);
            p->update();
        }
    });
    tool("zoomOut", "Уменьшить", [this] {
        if (auto* p = dynamic_cast<PlotWidget*>(views_->currentWidget())) {
            p->setZoom(p->zoom / 1.25);
            p->update();
        }
    });
    tool("fit", "Вписать в окно", [this] {
        if (auto* p = dynamic_cast<PlotWidget*>(views_->currentWidget()))
            p->resetView();
    });
    auto* grid = tool("grid", "Сетка", [] {});
    grid->setCheckable(true);
    grid->setChecked(true);
    connect(grid, &QAction::toggled, this, [this](bool on) {
        for (auto* p : findChildren<PlotWidget*>()) {
            p->grid = on;
            p->update();
        }
    });
    tool("split", "Показать нижнюю панель", [this] {
        auto* dock = project_.mode ? detectorDock_ : editorDock_;
        dock->setVisible(!dock->isVisible());
    });
    tool("rotate", "Стандартный вид", [this] {
        if (auto* p = dynamic_cast<PlotWidget*>(views_->currentWidget())) {
            p->yaw = 0;
            p->pitch = 0;
            p->update();
        }
    });
    tool("settings", "Новое независимое окно анализа", [this] {
        if (auto* plot = dynamic_cast<PlotWidget*>(views_->currentWidget()))
            openAnalysisWindow(plot->view);
    }, "independentAnalysisAction");
    auto* projection=plotBar_->addAction("ZY / ZX / XY");projection->setObjectName("layoutProjectionAction");
    projection->setToolTip("Проекция схемы в глобальных координатах: ZY, ZX или XY");
    connect(projection,&QAction::triggered,this,[this]{if(auto* plot=dynamic_cast<PlotWidget*>(views_->currentWidget());plot && plot->view==View::Layout){plot->layoutProjection=(plot->layoutProjection+1)%3;plot->update();}});
    plotBar_->addSeparator();
    scaleLabel_ = new QLabel("Масштаб:");
    plotBar_->addWidget(scaleLabel_);
    scaleBox_ = new DecimalSpinBox;
    scaleBox_->setObjectName("viewScale");
    scaleBox_->setRange(.2, 8);
    scaleBox_->setValue(1);
    scaleBox_->setSingleStep(.1);
    scaleBox_->setDecimals(2);
    scaleBox_->setFixedWidth(64);
    plotBar_->addWidget(scaleBox_);
    connect(scaleBox_, &QDoubleSpinBox::valueChanged, this, [this](double scale) {
        if (auto* p = dynamic_cast<PlotWidget*>(views_->currentWidget())) {
            p->setZoom(scale);
            p->update();
        }
    });
    layoutRaysLabel_ = new QLabel("На схеме, лучей на поле:"); plotBar_->addWidget(layoutRaysLabel_);
    layoutRays_ = integerSpin(13,3,101); layoutRays_->setObjectName("layoutRayCount");
    layoutRays_->setSingleStep(2); layoutRays_->setFixedWidth(64);
    layoutRays_->setToolTip("Число лучей на схеме. Сетка расчётных лучей задаётся в параметрах системы.");
    plotBar_->addWidget(layoutRays_);
    connect(layoutRays_,&QSpinBox::valueChanged,this,[this](int count){
        project_.workspace["layoutRays"]=count;
        if(results_) {results_->layoutRays=count; updatePlots(); rebuildTree();}
    });
    displayLabel_ = new QLabel("Лучей отображается:");
    plotBar_->addWidget(displayLabel_);
    displayRays_ = new QSpinBox;
    displayRays_->setObjectName("displayRayCount");
    displayRays_->setRange(0, 1000);
    displayRays_->setFixedWidth(64);
    plotBar_->addWidget(displayRays_);
    connect(displayRays_, &QSpinBox::valueChanged, this, [this](int n) {
        if (building_)
            return;
        project_.scene.displayRays = n;
        dirty_ = true;
        updatePlots();
    });
    auto* spacer = new QWidget;
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    plotBar_->addWidget(spacer);
    fieldBox_ = new QComboBox;
    fieldBox_->setObjectName("fieldCombo");
    fieldBox_->setToolTip("Поле зрения для анализа");
    plotBar_->addWidget(fieldBox_);
    connect(fieldBox_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (building_ || i < 0)
            return;
        field_ = i;
        recalculate();
    });
    detectorBox_ = new QComboBox;
    detectorBox_->setObjectName("detectorCombo");
    detectorBox_->setToolTip("Выбранный детектор");
    plotBar_->addWidget(detectorBox_);
    connect(detectorBox_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (results_) {
            results_->detector = std::max(0, i);
            updatePlots();
        }
    });
    connect(views_, &QTabWidget::currentChanged, this, [this](int) { activateWorkspace(); });

    navigator_ = new QDockWidget(this);
    navigator_->setObjectName("navigatorDock");
    auto* navigatorTitle = new QLabel("Навигатор оптической системы");
    navigatorTitle->setObjectName("navigatorTitle");
    navigator_->setTitleBarWidget(navigatorTitle);
    auto* navBody = new QWidget;
    auto* navLayout = new QVBoxLayout(navBody);
    navLayout->setContentsMargins(0, 0, 0, 0);
    navLayout->setSpacing(0);
    auto* searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(4, 4, 4, 4);
    searchRow->setSpacing(3);
    treeSearch_ = new QLineEdit;
    treeSearch_->setObjectName("treeSearch");
    treeSearch_->setPlaceholderText("Поиск по дереву");
    treeSearch_->setClearButtonEnabled(true);
    treeSearch_->setFixedHeight(23);
    searchRow->addWidget(treeSearch_, 1);
    auto navTool = [&](QString icon, QString tip, std::function<void()> fn) {
        auto* b = new QToolButton;
        b->setIcon(officeIcon(icon));
        b->setIconSize({14, 14});
        b->setFixedSize(23, 23);
        b->setToolTip(tip);
        searchRow->addWidget(b);
        connect(b, &QToolButton::clicked, this, std::move(fn));
    };
    navTool("settings", "Параметры системы", [this] {
        if (project_.mode)
            calculationParameters();
        else
            parameters();
    });
    navTool("add", "Развернуть дерево", [this] { tree_->expandAll(); });
    navTool("remove", "Свернуть дерево", [this] { tree_->collapseAll(); });
    navTool("split", "Колонки состояния", [this] {
        bool hidden = tree_->isColumnHidden(2);
        tree_->setColumnHidden(2, !hidden);
        tree_->setColumnHidden(3, !hidden);
    });
    navLayout->addLayout(searchRow);
    tree_ = new NavigatorTree;
    tree_->setObjectName("systemTree");
    tree_->setHeaderLabels({"Имя", "Значение", "", ""});
    tree_->setAlternatingRowColors(true);
    tree_->setIndentation(14);
    tree_->setIconSize({14, 14});
    tree_->setColumnWidth(0, 160);
    tree_->setColumnWidth(1, 102);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    tree_->header()->setStretchLastSection(false);
    tree_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(2, QHeaderView::Fixed);
    tree_->header()->setSectionResizeMode(3, QHeaderView::Fixed);
    tree_->setColumnWidth(2, 23);
    tree_->setColumnWidth(3, 23);
    tree_->headerItem()->setIcon(2, officeIcon("eye"));
    tree_->headerItem()->setIcon(3, officeIcon("circle"));
    navLayout->addWidget(tree_, 1);
    navigator_->setWidget(navBody);
    addDockWidget(Qt::LeftDockWidgetArea, navigator_);
    connect(treeSearch_, &QLineEdit::textChanged, this, [this] { filterTree(); });
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (building_ || !item)
            return;
        if (item->data(0, Qt::UserRole).isValid())
            selectRow(item->data(0, Qt::UserRole).toInt());
        if (item->data(0, Qt::UserRole + 2).isValid()) {
            building_ = true;
            sources_->selectRow(item->data(0, Qt::UserRole + 2).toInt());
            building_ = false;
        }
    });
    connect(tree_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int column) {
        if (column != 2 || !item->data(0, Qt::UserRole).isValid())
            return;
        int index = item->data(0, Qt::UserRole).toInt();
        if (hidden_.contains(index))
            hidden_.remove(index);
        else
            hidden_.insert(index);
        item->setIcon(2, officeIcon(hidden_.contains(index) ? "hidden" : "eye"));
        updatePlots();
    });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int) {
        if (item->data(0, Qt::UserRole + 1).toString() == "parameters") {
            if (project_.mode)
                calculationParameters();
            else
                parameters();
        } else if (item->data(0, Qt::UserRole + 2).isValid()) {
            showEditor();
            editors_->setCurrentWidget(sources_);
        } else if (item->data(0, Qt::UserRole + 4).isValid())
            addView(View(item->data(0, Qt::UserRole + 4).toInt()));
        else if (item->data(0, Qt::UserRole).isValid())
            showEditor();
    });

    editorDock_ = new QDockWidget("Редактор поверхностей", this);
    editorDock_->setObjectName("editorDock");
    editors_ = new QTabWidget;
    editors_->setObjectName("editorTabs");
    surfaces_ = new QTableWidget;
    objects_ = new QTableWidget;
    sources_ = new QTableWidget;
    surfaces_->setObjectName("surfaceTable");
    surfaces_->installEventFilter(this);
    objects_->setObjectName("objectTable");
    sources_->setObjectName("sourceTable");
    editorDock_->setWidget(editors_);
    addDockWidget(Qt::BottomDockWidgetArea, editorDock_);
    detectorDock_ = new QDockWidget("Карта облучённости — Детектор 1", this);
    detectorDock_->setObjectName("detectorDock");
    detectorPlot_ = new PlotWidget(View::Detector);
    detectorPlot_->officePresentation = true;
    detectorPlot_->setMinimumHeight(160);
    detectorDock_->setWidget(detectorPlot_);
    addDockWidget(Qt::BottomDockWidgetArea, detectorDock_);
    detectorDock_->hide();
    for (auto* dock : {editorDock_, detectorDock_}) {
        auto* title = new QWidget;
        title->setStyleSheet("background:#e8eff7");
        auto* row = new QHBoxLayout(title);
        row->setContentsMargins(9, 3, 5, 3);
        row->setSpacing(4);
        auto* label = new QLabel(dock->windowTitle());
        label->setStyleSheet("color:#245f99;font-weight:bold;font-size:11px");
        row->addWidget(label, 1);
        auto* close = new QToolButton;
        close->setText("×");
        close->setFixedSize(14, 14);
        close->setStyleSheet("border:0;background:transparent;color:#7c8fa1;padding:0");
        row->addWidget(close);
        connect(close, &QToolButton::clicked, dock, &QDockWidget::hide);
        connect(dock, &QWidget::windowTitleChanged, label, &QLabel::setText);
        dock->setTitleBarWidget(title);
    }
    configureTable(surfaces_, {"№",
                               "Комментарий",
                               "Тип",
                               "Радиус, мм",
                               "Толщина, мм",
                               "Материал",
                               "Полудиам., мм",
                               "Коника",
                               "ΔX, мм",
                               "ΔY, мм",
                               "ΔZ, мм",
                               "Rx, °",
                               "Ry, °",
                               "Rz, °",
                               "T",
                               "R",
                               "A4",
                               "A6",
                               "A8",
                               "A10", "A12", "A14", "A16", "A18", "A20", "A22",
                               "A3", "A5", "A7", "A9", "A11", "A13", "A15", "A17", "A19", "A21"});
    configureTable(objects_, {"№", "Имя", "Тип", "Свойство", "X, мм", "Y, мм", "Z, мм", "Rx, °",
                              "Ry, °", "Rz, °", "Ширина, мм", "Высота, мм", "Длина, мм", "R1, мм",
                              "R2, мм", "Материал", "Отражение", "Nx", "Ny"});
    configureTable(sources_, {"№", "Имя", "Форма", "Распределение", "X, мм", "Y, мм", "Z, мм",
                              "Rx, °", "Ry, °", "Rz, °", "Ширина, мм", "Высота, мм", "Конус, °",
                              "Мощность, Вт", "λ, мкм"});
    surfaces_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    surfaces_->horizontalHeader()->moveSection(2, 1);
    surfaces_->horizontalHeader()->moveSection(surfaces_->horizontalHeader()->visualIndex(14), 6);
    surfaces_->horizontalHeader()->moveSection(surfaces_->horizontalHeader()->visualIndex(15), 7);
    // Translation columns precede rotation columns, matching the default operation order.
    surfaces_->horizontalHeaderItem(14)->setText("Покрытие T");
    surfaces_->horizontalHeaderItem(15)->setText("Покрытие R");
    surfaces_->setColumnWidth(0, 38);
    objects_->setColumnWidth(0, 38);
    sources_->setColumnWidth(0, 38);
    for (auto* table : {surfaces_, objects_, sources_}) {
        table->setColumnWidth(1, 160);
        table->verticalHeader()->setDefaultSectionSize(23);
    }
    for (int c : {3, 4, 14, 15})
        surfaces_->setColumnWidth(c, 80);
    surfaces_->setColumnWidth(2, 100);
    surfaces_->setColumnWidth(5, 90);
    surfaces_->setColumnWidth(6, 112);
    surfaces_->setColumnWidth(7, 85);
    surfaces_->setColumnWidth(2, 120);
    surfaces_->setColumnWidth(14, 110);
    surfaces_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(surfaces_, &QWidget::customContextMenuRequested, this, [this](QPoint point) {
        QMenu menu;
        const auto* item = surfaces_->itemAt(point);
        if (item && item->row() > 0 && item->row() <= int(project_.system.surfaces.size())) {
            const int row = item->row() - 1;
            for (int column : {item->column()}) {
                if(column!=3 && column!=4)continue;
                auto* action = menu.addAction(column == 3 ? "Связь радиуса…" : "Расчёт толщины…");
                connect(action, &QAction::triggered, this, [this, row, column] {
                    selectRow(row);
                    solveParameter(column);
                });
            }
            menu.addSeparator();
        }
        menu.addAction("Копировать строки\tCtrl+C",this,&Window::copySurfaces);
        menu.addAction("Вставить строки\tCtrl+V",this,&Window::pasteSurfaces);
        menu.addAction("Удалить строки\tDelete",this,&Window::removeSurfaces);
        menu.addAction("Вверх\tCtrl+↑",this,[this]{moveSurface(-1);});
        menu.addAction("Вниз\tCtrl+↓",this,[this]{moveSurface(1);});
        menu.addAction("Тип, профиль и апертура…",this,&Window::surfaceShape);
        auto* advanced = menu.addAction("Расширенные параметры поверхностей");
        advanced->setCheckable(true);
        advanced->setChecked(advancedSurfaces_);
        connect(advanced, &QAction::toggled, this, [this](bool on) {
            advancedSurfaces_ = on;
            project_.workspace["advancedSurfaceColumns"] = on;
            rebuildEditors();
        });
        menu.exec(surfaces_->viewport()->mapToGlobal(point));
    });
    connect(surfaces_, &QTableWidget::cellDoubleClicked, this, [this](int row, int column) {
        if (row > 0 && row <= int(project_.system.surfaces.size()) && (column == 3 || column == 4) &&
            isSolved(project_.system, column == 3 ? SolveParameter::Radius : SolveParameter::Thickness, row - 1)) {
            selectRow(row - 1);
            solveParameter(column);
            return;
        }
        if (row > 0 && row <= int(project_.system.surfaces.size()) && column == 6) {
            selectRow(row - 1);
            surfaceShape();
            return;
        }
        if (row > 0 && row <= int(project_.system.surfaces.size()) &&
            (column == 11 || (column == 14 && !advancedSurfaces_))) {
            selectRow(row - 1);
            properties(column);
        }
    });
    connect(surfaces_, &QTableWidget::cellChanged, this,
            [this](int r, int c) { editSurface(r, c); });
    connect(objects_, &QTableWidget::cellChanged, this, [this](int r, int c) { editObject(r, c); });
    connect(sources_, &QTableWidget::cellChanged, this, [this](int r, int c) { editSource(r, c); });
    connect(surfaces_, &QTableWidget::currentCellChanged, this, [this](int row) {
        if (!building_ && row > 0 && row <= int(project_.system.surfaces.size()))
            selectRow(row - 1);
    });
    connect(objects_, &QTableWidget::currentCellChanged, this, [this](int row) {
        if (!building_ && row >= 0)
            selectRow(row);
    });
    status_ = new QLabel;
    status_->setStyleSheet("color:white");
    statusBar()->addWidget(status_, 1);
    auto* cursorCoordinates=new QLabel;cursorCoordinates->setObjectName("mainCursorCoordinates");
    statusBar()->addPermanentWidget(cursorCoordinates);
    for(auto* plot:findChildren<PlotWidget*>())connect(plot,&PlotWidget::cursorPosition,cursorCoordinates,&QLabel::setText);
    auto* messages=new QDockWidget("Сообщения",this);messages->setObjectName("messagesDock");
    auto* messageText=new QPlainTextEdit;messageText->setReadOnly(true);messageText->setObjectName("dataMessages");messages->setWidget(messageText);
    addDockWidget(Qt::BottomDockWidgetArea,messages);splitDockWidget(editorDock_,messages,Qt::Vertical);messages->setMaximumHeight(150);messages->hide();viewMenu->addAction(messages->toggleViewAction());
    progress_ = new QProgressBar;
    progress_->setMaximumWidth(190);
    progress_->hide();
    statusBar()->addPermanentWidget(progress_);
    viewMenu->addAction(navigator_->toggleViewAction());
    viewMenu->addAction(editorDock_->toggleViewAction());
    connect(modes_, &QTabBar::currentChanged, this, [this](int index) {
        if (building_)
            return;
        if (index < 2)
            changeMode(index);
        else
            buildRibbon();
    });
    debounce_.setSingleShot(true);
    debounce_.setInterval(120);
    connect(&debounce_, &QTimer::timeout, this, [this] { recalculate(); });
    connect(&analysisWatcher_, &QFutureWatcherBase::finished, this, [this] {
        analysisRunning_ = false;
        if (analysisPending_) { recalculate(); return; }
        if (analysisCancel_->load() || project_.mode != 0 || analysisRevision_ != revision_) return;
        auto completed = analysisWatcher_.result();
        completed->scene = std::move(results_->scene);
        completed->detectorStats = std::move(results_->detectorStats);
        completed->detector = results_->detector;
        completed->layoutRays = results_->layoutRays;
        completed->selected = selected_;
        results_ = std::move(completed);
        status_->setText(results_->summary);
        status_->setToolTip(results_->geometryWarning);
        if(auto* messages=findChild<QPlainTextEdit*>("dataMessages")){messages->setPlainText(results_->geometryWarning);
            if(!results_->geometryWarning.isEmpty())findChild<QDockWidget*>("messagesDock")->show();else findChild<QDockWidget*>("messagesDock")->hide();}
        updatePlots();
    });
    connect(&watcher_, &QFutureWatcher<SceneTrace>::finished, this, [this] {
        progress_->hide();
        if (auto* trace = findChild<QToolButton*>("traceSceneButton"))
            trace->setText("Трасси-\nровка");
        try {
            auto result = watcher_.result();
            if (!sceneJobObsolete_ && jobRevision_ == revision_) {
                results_->scene = std::move(result);
                results_->detectorStats.clear();
                for (const auto& dt : results_->scene->detectors) {
                    const auto& o = project_.scene.objects.at(dt.objectIndex);
                    results_->detectorStats.push_back(detectorStatistics(dt, o.size.x, o.size.y));
                }
                updatePlots();
                const auto& scene = project_.scene;
                const auto count =
                    std::count_if(scene.objects.begin(), scene.objects.end(),
                                  [](const auto& o) { return o.kind == ObjectKind::Detector; });
                status_->setText(
                    QString("Режим: непоследовательный    Объектов: %1    Источников: %2    "
                            "Детекторов: %3    Лучей: %4    Сегментов ≤ %5    %6")
                        .arg(scene.objects.size() - count)
                        .arg(scene.sources.size())
                        .arg(count)
                        .arg(results_->scene->launched)
                        .arg(scene.maxSegments)
                        .arg(results_->scene->cancelled ? "Расчёт остановлен" : "Расчёт завершён"));
                if (project_.mode == 1) {
                    int previousTab = views_->currentIndex();
                    addView(View::Detector);
                    views_->setCurrentIndex(previousTab);
                    detectorDock_->show();
                    rebuildTree();
                } else
                    recalculate();
            } else if (project_.mode == 1)
                status_->setText("Сцена изменилась — запустите расчёт заново");
        } catch (const std::exception& e) {
            error(e);
        }
        sceneBusy_ = false;
    });
    try {
        optics::autofocus(project_.system, project_.catalog);
    } catch (...) {
    }
    changeMode(0);
    resizeDocks({navigator_}, {285}, Qt::Horizontal);
    resizeDocks({editorDock_}, {245}, Qt::Vertical);
    uiReady_ = true;
    QTimer::singleShot(0, this, [this] { fitRibbon(); });
}
Window::~Window() {
    analysisCancel_->store(true);
    analysisWatcher_.waitForFinished();
    cancel_->store(true);
    optimizationCancel_->store(true);
    watcher_.waitForFinished();
    optimizationWatcher_.waitForFinished();
}
void Window::error(const std::exception& e) {
    QMessageBox::warning(this, "Проверка данных", QString::fromUtf8(e.what()));
}
void Window::checkpoint() {
    undo_.push_back(serializeProject(project_));
    if (undo_.size() > 100)
        undo_.pop_front();
    redo_.clear();
}
void Window::changed(bool rebuild) {
    if(auto* formal=findChild<QAction*>("formalGeometryAction"))formal->setChecked(project_.system.formalGeometry);
    analysisCancel_->store(true);
    try { applySolves(project_.system, project_.catalog); }
    catch (const std::exception&) { /* recalculate reports an invalid constraint without stale analyses */ }
    if (!project_.system.solves.empty()) rebuild = true;
    dirty_ = true;
    ++revision_;
    if (results_) {
        results_->scene.reset();
        results_->detectorStats.clear();
    }
    if (rebuild) {
        rebuildEditors();
        rebuildTree();
    }
    debounce_.start();
    setWindowTitle("Optical CAD — Оптический модуль — " +
                   (path_.isEmpty()
                        ? str(project_.mode ? project_.scene.name : project_.system.name)
                        : QFileInfo(path_).fileName()) +
                   " *");
}
void Window::undo(bool redo) {
    auto& from = redo ? redo_ : undo_;
    auto& to = redo ? undo_ : redo_;
    if (from.empty())
        return;
    auto bytes = from.takeLast();
    to.push_back(serializeProject(project_));
    project_ = deserializeProject(bytes, false);
    changed();
    changeMode(project_.mode);
}
void Window::setProject(Project p) {
    applySolves(p.system, p.catalog);
    parkWorkspace();
    while (views_->count()) {
        auto* w = views_->widget(0);
        views_->removeTab(0);
        delete w;
    }
    project_ = std::move(p);
    if(auto* formal=findChild<QAction*>("formalGeometryAction"))formal->setChecked(project_.system.formalGeometry);
    advancedSurfaces_ = project_.workspace["advancedSurfaceColumns"].toBool(false);
    undo_.clear();
    redo_.clear();
    dirty_ = false;
    ++revision_;
    cancel_->store(true);
    optimizationCancel_->store(true);
    if (results_)
        results_->scene.reset();
    selected_ = 0;
    field_ = 0;
    changeMode(project_.mode);
    if (project_.workspace["docks"].isString())
        restoreState(QByteArray::fromBase64(project_.workspace["docks"].toString().toLatin1()));
    setWindowTitle("Optical CAD — Оптический модуль — " +
                   str(project_.mode ? project_.scene.name : project_.system.name));
}
void Window::changeMode(int mode) {
    if (building_ || mode < 0 || mode > 1)
        return;
    if (views_->count()) {
        QJsonArray tabs;
        for (int i = 0; i < views_->count(); ++i)
            if (auto* p = dynamic_cast<PlotWidget*>(views_->widget(i)))
                tabs.append(int(p->view));
        project_.workspace[project_.mode ? "nonsequentialViews" : "sequentialViews"] = tabs;
    }
    if (sceneBusy_ && mode != project_.mode) {
        cancel_->store(true);
        sceneJobObsolete_ = true;
    }
    project_.mode = mode;
    building_ = true;
    modes_->setCurrentIndex(mode);
    building_ = false;
    selected_ = 0;
    hidden_.clear();
    parkWorkspace();
    while (views_->count()) {
        auto* w = views_->widget(0);
        views_->removeTab(0);
        delete w;
    }
    buildRibbon();
    rebuildEditors();
    rebuildTree();
    setWindowTitle("Optical CAD — Оптический модуль — " +
                   (path_.isEmpty() ? str(mode ? project_.scene.name : project_.system.name)
                                    : QFileInfo(path_).fileName()) +
                   (dirty_ ? " *" : ""));
    fieldBox_->setEnabled(mode == 0);
    detectorBox_->setEnabled(mode == 1);
    addView(mode ? View::Scene : View::Layout);
    editorPage_ = new QWidget;
    editorPage_->setObjectName("editorWorkspace");
    auto* pageLayout = new QVBoxLayout(editorPage_);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    int editorTab =
        views_->addTab(editorPage_, mode ? "Редактор объектов" : "Редактор поверхностей");
    views_->tabBar()->setTabButton(editorTab, QTabBar::RightSide, nullptr);
    if (mode) {
        editorDock_->hide();
        detectorDock_->show();
        resizeDocks({detectorDock_}, {250}, Qt::Vertical);
    } else {
        detectorDock_->hide();
        editorDock_->show();
    }
    for (auto* action : plotBar_->actions())
        if (auto* wa = qobject_cast<QWidgetAction*>(action)) {
            QWidget* w = wa->defaultWidget();
            if (w == fieldBox_ || w == scaleBox_ || w == scaleLabel_ || w == layoutRays_ || w == layoutRaysLabel_)
                action->setVisible(mode == 0);
            if (w == detectorBox_ || w == displayRays_ || w == displayLabel_)
                action->setVisible(mode == 1);
        }
    {
        QSignalBlocker raysBlock(layoutRays_);
        layoutRays_->setValue(std::clamp(project_.workspace["layoutRays"].toInt(13),3,101));
        QSignalBlocker block(displayRays_);
        displayRays_->setValue(project_.scene.displayRays);
    }
    recalculate();
    activateWorkspace();
    const auto saved =
        project_.workspace[mode ? "nonsequentialViews" : "sequentialViews"].toArray();
    for (auto v : saved) {
        int id = v.toInt(-1);
        if (id >= 0 && id <= 14 && ((mode == 1) == (id == 8 || id == 9 || id == 14)))
            addView(View(id));
    }
}
void Window::buildRibbon() {
    ribbon_->setProperty("naturalWidth", 0);
    ribbon_->setProperty("compressionSteps", 0);
    ribbon_->setProperty("availableWidth", 0);
    if (auto* old = ribbon_->layout()) {
        while (auto* item = old->takeAt(0)) {
            if (auto* retiring = item->widget()) {
                // A ribbon command can switch modes from inside its own click handler.
                retiring->hide();
                retiring->setParent(nullptr);
                retiring->deleteLater();
            }
            delete item;
        }
        delete old;
    }
    auto* row = new QHBoxLayout(ribbon_);
    row->setContentsMargins(6, 2, 4, 2);
    row->setSpacing(2);
    auto group = [&](QString title) {
        auto* g = new RibbonGroup(title);
        row->addWidget(g);
        return g;
    };
    auto unavailable = [](QToolButton* b, QString reason) {
        b->setEnabled(false);
        b->setToolTip("Ещё не реализовано: " + reason);
    };
    auto* files = group("Файлы");
    auto* fileColumn = files->column();
    files->small(fileColumn,"folder","Открыть…",[this]{open();},"openProjectButton");
    files->small(fileColumn,"catalog","Примеры…",[this]{openExamples();},"examplesButton");
    files->small(fileColumn,"save","Сохранить",[this]{save();},"saveProjectButton");
    auto validate = [this] {
        auto errors = project_.mode ? project_.scene.validate(project_.catalog)
                                    : project_.system.validate(project_.catalog);
        QMessageBox::information(this, "Проверка",
                                 errors.empty()
                                     ? "Параметры и геометрия допустимы. Взаимные пересечения "
                                       "прозрачных тел требуют отдельной проверки."
                                     : str(errors.front()));
    };
    auto analysisIcon = [](View v) {
        switch (v) {
        case View::Layout:
            return "layout";
        case View::Spot:
            return "spot";
        case View::Fan:
            return "fan";
        case View::OPD:
            return "opd";
        case View::Wavefront:
            return "wavefront";
        case View::PSF:
            return "psf";
        case View::MTF:
            return "mtf";
        case View::RMS:
            return "rms";
        case View::Scene:
            return "scene";
        case View::Detector:
            return "map";
        default:
            return "wave";
        }
    };
    auto analysis = [&](RibbonGroup* g, QVBoxLayout* col, View v, QString label = {}) {
        return g->small(
            col, analysisIcon(v), label.isEmpty() ? viewName(v) : label,
            [this, v] {
                if ((v == View::Scene || v == View::Detector || v == View::DetectorProfile) != (project_.mode == 1))
                    changeMode(v == View::Scene || v == View::Detector || v == View::DetectorProfile ? 1 : 0);
                addView(v);
            },
            "analysis_" + QString::number(int(v)));
    };
    const int tab = modes_->currentIndex();
    if (tab == 2) {
        auto* g = group("Анализ системы");
        g->large("ray", "Одиночный\nлуч", [this] { rayReport(); });
        g->large("paraxial", "Параксиальная\nтрассировка", [this] { paraxialReport(); });
        g->large("layout", "Описание\nсистемы", [this] { prescription(); });
        if (!project_.mode) {
            g = group("Геометрический анализ");
            auto* col = g->column();
            for (auto v : {View::Spot, View::Fan, View::RMS})
                analysis(g, col, v);
            col = g->column();
            for (auto v : {View::Longitudinal, View::FieldCurvature, View::ChromaticFocus})
                analysis(g, col, v);
            g = group("Волновой анализ");
            col = g->column();
            for (auto v : {View::OPD, View::Wavefront, View::PSF})
                analysis(g, col, v);
            col = g->column();
            for (auto v : {View::MTF, View::GeometricMTF})
                analysis(g, col, v);
        } else {
            g = group("Сцена и приёмники");
            g->large("scene", "3D-модель\nхода лучей", [this] { addView(View::Scene); });
            g->large("map", "Карта\nоблучённости", [this] { addView(View::Detector); });
            auto* col = g->column();
            analysis(g, col, View::DetectorProfile, "Профили и статистика");
            g->small(col, "import", "Сводка детектора в CSV", [this] { exportDetectorStatistics(); }, "detectorStatisticsCSVButton");
        }
        g = group("Данные");
        g->large("import", "Выгрузка\nданных", [this] { exportCSV(); }, "csvButton");
        row->addStretch();
        return;
    }
    if (tab == 3) {
        auto* g = group("Оптимизация");
        auto* b =
            g->large("optimize", "Оптимизация\nрадиусов", [this] { optimize(); }, "optimizeButton");
        b->setEnabled(!project_.mode);
        b = g->large("focus", "Автофокус", [this] { autofocus(); }, "autofocusButton");
        b->setEnabled(!project_.mode);
        auto* col = g->column();
        b = g->small(col, "settings", "Редактор функции качества",
                     [this] { optimizationSettings(); }, "meritEditorButton");
        b->setEnabled(!project_.mode);
        b = g->small(col, "optimize", "Оптимизация по настройкам",
                     [this] { optimize(true); }, "customOptimizeButton");
        b->setEnabled(!project_.mode);
        auto* stateColumn=g->column();
        b=g->small(stateColumn,"settings","Конфигурации и общий поиск",[this]{designStudies();},"configurationsButton");b->setEnabled(!project_.mode);
        b = g->small(stateColumn, "thermo", "Термоконфигурации…", [this] { thermalConfigurations(); },
                     "thermalConfigurationsButton");
        b->setEnabled(!project_.mode);
        b = g->small(stateColumn, "optimize", "Термооптимизация…", [this] { thermalGeometryOptimization(); },
                     "thermalGeometryButton");
        b->setEnabled(!project_.mode);
        auto* focusColumn=g->column();
        b=g->small(focusColumn,"focus","Фокус: все поля и волны",[this]{autofocus(true);},"allFieldsFocusButton");
        b->setEnabled(!project_.mode);
        g->small(col, "remove", "Остановить оптимизацию", [this] {
            optimizationCancel_->store(true);
        }, "cancelOptimizationButton");
        row->addStretch();
        return;
    }
    if(tab==4){auto* g=group("Производственные допуски");auto* b=g->large("rms","Допуски и\nкомпенсаторы",[this]{designStudies(true);},"tolerancesButton");b->setEnabled(!project_.mode);auto* col=g->column();b=g->small(col,"settings","Конфигурации системы",[this]{designStudies();},"toleranceConfigurationsButton");b->setEnabled(!project_.mode);row->addStretch();return;}
    if (tab == 5) {
        auto* g = group("Оптические материалы");
        g->large("catalog", "Каталог\nстёкол", [this] { catalog(); }, "glassCatalogButton");
        auto* col = g->column();
        g->small(col, "nd", "Задать вручную", [this] { manualMaterial(); });
        g->small(col, "import", "Импорт каталога", [this] { importCatalog(); }, "importCatalogButton");
        row->addStretch();
        return;
    }
    if (tab == 7) {
        auto* g = group("Окна рабочей области");
        g->large(project_.mode ? "scene" : "layout",
                 project_.mode ? "3D-модель\nхода лучей" : "Схема\nсистемы",
                 [this] { addView(project_.mode ? View::Scene : View::Layout); });
        g->large("editor", project_.mode ? "Редактор\nобъектов" : "Редактор\nповерхностей",
                 [this] { showEditor(); });
        auto* col = g->column();
        g->small(col, "map", "Показать нижнюю панель",
                 [this] { (project_.mode ? detectorDock_ : editorDock_)->show(); });
        g->small(col, "eye", "Показать все элементы", [this] {
            hidden_.clear();
            rebuildTree();
            updatePlots();
        });
        row->addStretch();
        return;
    }
    if (!project_.mode) {
        auto* g = group("Система");
        g->large("editor", "Параметры\nсистемы", [this] { parameters(); }, "parametersButton");
        auto* col = g->column();
        g->small(col, "aperture", "Апертура", [this] { parameters(); });
        g->small(col, "field", "Поля зрения", [this] { editFields(); }, "fieldsButton");
        g->small(col, "wave", "Длины волн", [this] { parameters(); });
        col = g->column();
        g->small(col, "polarization", "Поляризация…", [this] { editPolarization(); }, "polarizationButton");
        g->small(col, "thermo", "Термофокус…", [this] { thermalFocusReport(); }, "thermalFocusButton");
        g->small(col, "check", "Проверка", validate);
        g = group("Поверхности");
        g->large(
            "editor", "Редактор\nповерхностей", [this] { showEditor(); }, "surfaceEditorButton");
        col = g->column();
        g->small(col, "add", "Добавить", [this] { addSurface(); }, "addSurfaceButton");
        g->small(col, "remove", "Удалить", [this] { removeRow(); }, "deleteSurfaceButton");
        g->small(
            col, "stop", "Диафрагма",
            [this] {
                if (selected_ < 0 || selected_ >= int(project_.system.surfaces.size()))
                    return;
                checkpoint();
                project_.system.stop = selected_;
                changed();
            },
            "stopButton");
        col = g->column();
        g->small(col, "copy", "Копировать строки", [this] { copySurfaces(); },"copySurfacesButton");
        g->small(col, "paste", "Вставить строки", [this] { pasteSurfaces(); },"pasteSurfacesButton");
        g->small(col, "tilt", "Наклон", [this] { properties(11); });
        g = group("Элементы");
        g->large("lens", "Линза", [this] { addLens(); }, "addLensButton");
        g->large("mirror", "Зеркало", [this] {
            if (!addSurface()) return;
            project_.system.surfaces[selected_].kind = SurfaceKind::Mirror;
            changed();
        });
        unavailable(g->large("prism", "Призма", {}), "призма из произвольных граней");
        g->large("ray", "Объект", [this] { parameters(); });
        g->large("image", "Плоскость\nизобр.", [this] { parameters(); });
        g->large("focus", "Автофокус", [this] { autofocus(); }, "autofocusButton");
        g = group("Материалы");
        g->large("catalog", "Каталог\nстёкол", [this] { catalog(); }, "glassCatalogButton");
        col = g->column();
        g->small(col, "nd", "Задать вручную", [this] { manualMaterial(); });
        g->small(col, "import", "Импорт каталога", [this] { importCatalog(); }, "importCatalogButton");
        g->small(col, "coating", "Покрытие…", [this] { editCoating(); }, "filmCoatingButton");
        g = group("Расчёт");
        g->large("trace", "Трасси-\nровка", [this] { recalculate(); }, "traceButton");
        col = g->column();
        g->small(col, "paraxial", "Параксиальная", [this] { paraxialReport(); });
        g->small(col, "rays", "Число лучей", [this] { parameters(); });
        g->small(col, "optimize", "Оптимизация", [this] { optimize(); }, "optimizeButton");
        g = group("Анализ");
        g->large("layout", "Схема\nсистемы", [this] { addView(View::Layout); }, "analysis_0");
        g->large("spot", "Точечная\nдиаграмма", [this] { addView(View::Spot); }, "analysis_1");
        col = g->column();
        analysis(g, col, View::MTF);
        analysis(g, col, View::Fan, "Аберрации");
        analysis(g, col, View::OPD);
        col = g->column();
        analysis(g, col, View::Wavefront);
        analysis(g, col, View::PSF);
        analysis(g, col, View::RMS);
        g = group("Обмен");
        col = g->column();
        unavailable(g->small(col, "step", "Экспорт STEP", {}), "экспорт CAD геометрии");
        g->small(col, "import", "Выгрузка данных", [this] { exportCSV(); }, "csvButton");
        g->small(col, "focus", "Дефокус", [this] { parameters(); });
        g=group("Координаты");col=g->column();
        g->small(col,"aperture","Профиль и апертура…",[this]{surfaceShape();},"shapeButton");
        g->small(col,"tilt","Локальные системы…",[this]{coordinates();},"coordinateButton");
        g->small(col,"paraxial","Первый порядок 4×4",[this]{firstOrderReport();},"firstOrderButton");
        // Extended analyses are on the dedicated Analysis context tab.
    } else {
        auto* g = group("Система");
        g->large("editor", "Редактор\nобъектов", [this] { showEditor(); }, "objectEditorButton");
        auto* col = g->column();
        g->small(
            col, "editor", "Параметры расчёта", [this] { calculationParameters(); },
            "sceneParametersButton");
        g->small(col, "fan", "Предел сегментов", [this] { calculationParameters(); });
        g->small(col, "polarization", "Поляризация…", [this] { editPolarization(); }, "polarizationButton");
        g = group("Объекты");
        g->large("lens", "Линза", [this] { addObject(ObjectKind::Lens); }, "object_0");
        g->large("mirror", "Зеркало", [this] { addObject(ObjectKind::Mirror); }, "object_1");
        auto* prism =
            g->large("prism", "Призма", [this] { addObject(ObjectKind::Prism); }, "object_6");
        prism->setToolTip("Замкнутая треугольная призма: ширина X, высота Y, глубина Z; угол "
                          "вершины 2 atan(X / (2 Z))");
        g->large("box", "Тело", [this] { addObject(ObjectKind::Box); }, "object_3");
        g->large("sphere", "Сфера", [this] { addObject(ObjectKind::Sphere); }, "object_2");
        g->large("cylinder", "Цилиндр", [this] { addObject(ObjectKind::Cylinder); }, "object_4");
        unavailable(g->large("cad", "Импорт\nCAD", {}), "STEP/IGES");
        g = group("Источники");
        g->large("source", "Точечный", [this] { addSource(SourceShape::Point); }, "source_0");
        col = g->column();
        g->small(
            col, "rectangleSource", "Прямоугольный", [this] { addSource(SourceShape::Rectangle); },
            "source_1");
        g->small(
            col, "ellipseSource", "Эллиптический", [this] { addSource(SourceShape::Ellipse); },
            "source_2");
        unavailable(g->small(col, "import", "Из файла", {}), "измеренные диаграммы источников");
        col = g->column();
        g->small(col, "source", "Распределение", [this] { sourceProperties(3); });
        g->small(col, "source", "Мощность", [this] { sourceProperties(13); });
        g->small(col, "rays", "Число лучей", [this] { calculationParameters(); });
        g = group("Приёмники");
        g->large(
            "detector", "Детектор\nплоский", [this] { addObject(ObjectKind::Detector); },
            "addDetectorButton");
        col = g->column();
        unavailable(g->small(col, "material", "Объёмный", {}), "объёмные детекторы");
        unavailable(g->small(col, "ellipseSource", "Поверхностный", {}),
                    "детектор на произвольной поверхности");
        unavailable(g->small(col, "axes", "Сист. координат", {}),
                    "иерархические системы координат");
        g = group("Свойства");
        col = g->column();
        g->small(col, "axes", "Положение", [this] { properties(4); });
        g->small(col, "tilt", "Наклон", [this] { properties(7); });
        g->small(col, "material", "Материал", [this] { catalog(); });
        col = g->column();
        g->small(col, "coating", "Покрытие…", [this] { editCoating(); }, "filmCoatingButton");
        g->small(col, "scatter", "Рассеяние", [this] { properties(3); });
        g->small(col, "check", "Проверка тел", validate);
        g = group("Расчёт и анализ");
        g->large(
            "trace", sceneBusy_ ? "Остано-\nвить" : "Трасси-\nровка",
            [this] {
                if (sceneBusy_)
                    cancel_->store(true);
                else
                    runScene();
            },
            "traceSceneButton");
        g->large("scene", "3D-модель\nхода лучей", [this] { addView(View::Scene); }, "analysis_8");
        g->large("map", "Карта\nоблуч.", [this] { addView(View::Detector); }, "analysis_9");
        col = g->column();
        g->small(col, "mtf", "Шкала лог/лин", [this] {
            for (auto* p : findChildren<PlotWidget*>())
                if (p->view == View::Detector) {
                    p->logarithmic = !p->logarithmic;
                    p->update();
                }
        });
        g->small(col, "import", "Выгрузка данных", [this] { exportCSV(); }, "csvButton");
        unavailable(g->small(col, "split", "Смешанный режим", {}),
                    "совместная трассировка двух библиотек");
        g = group("Обмен");
        col = g->column();
        unavailable(g->small(col, "step", "Экспорт STEP", {}), "экспорт CAD геометрии");
        g->small(col, "import", "Импорт каталога", [this] { importCatalog(); }, "importCatalogButton");
    }
    row->addStretch();
    ribbon_->setProperty("naturalWidth", row->sizeHint().width());
    QTimer::singleShot(0, this, [this] { fitRibbon(); });
}

void Window::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    if (uiReady_)
        QTimer::singleShot(0, this, [this] { fitRibbon(); });
}
void Window::fitRibbon() {
    auto* scroll = findChild<QScrollArea*>("ribbonScroll");
    if (!scroll || !ribbon_->layout())
        return;
    // Collapse command groups into menus while retaining readable labels.
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    QList<RibbonGroup*> groups;for(auto* child:ribbon_->findChildren<QWidget*>(QString(),Qt::FindDirectChildrenOnly))if(auto* group=dynamic_cast<RibbonGroup*>(child))groups.push_back(group);
    for(auto* group:groups)group->setCompact(false);
    for (auto* button : ribbon_->findChildren<QToolButton*>()) {
        if (!button->property("ribbonCommand").toBool()) continue;
        button->setStyleSheet("font-size:13px;font-weight:600");
        if(button->objectName()=="autofocusButton" && !button->menu()){
            auto* choices=new QMenu(button);
            const QStringList labels={"Минимум RMS пятна","Параксиальный фокус","Минимум RMS волновой аберрации"};
            for(int i=0;i<labels.size();++i){auto* a=choices->addAction(labels[i]);a->setCheckable(true);a->setChecked(project_.workspace.value("focusCriterion").toInt()==i);
                connect(a,&QAction::triggered,this,[this,i,choices]{checkpoint();project_.workspace["focusCriterion"]=i;dirty_=true;for(int j=0;j<choices->actions().size();++j)choices->actions()[j]->setChecked(j==i);autofocus();});}
            button->setMenu(choices);button->setPopupMode(QToolButton::MenuButtonPopup);
        }
        const int size = button->property("largeCommand").toBool() ? 32 : 18;
        button->setIconSize({size,size}); button->updateGeometry();
    }
    for (auto* layout : ribbon_->findChildren<QLayout*>()) layout->invalidate();
    ribbon_->layout()->activate();
    const int available=scroll->viewport()->width();
    for(auto it=groups.rbegin();it!=groups.rend() && ribbon_->layout()->minimumSize().width()>available;++it){(*it)->setCompact(true);ribbon_->layout()->invalidate();ribbon_->layout()->activate();}
    ribbon_->setMinimumWidth(0);
    ribbon_->resize(std::max(available,ribbon_->minimumSizeHint().width()),ribbon_->height());
    ribbon_->updateGeometry();
}

void Window::parkWorkspace() {
    // These widgets are shared between pages, so they must survive page replacement.
    plotBar_->setParent(this);
    plotBar_->hide();
    editors_->setParent(editorDock_);
    editorDock_->setWidget(editors_);
    editorPage_ = nullptr;
}
void Window::activateWorkspace() {
    if (!editorDock_ || !editorPage_)
        return;
    if (views_->currentWidget() == editorPage_) {
        plotBar_->hide();
        plotBar_->setParent(this);
        editorDock_->setWidget(nullptr);
        editors_->setParent(editorPage_);
        editorPage_->layout()->addWidget(editors_);
        editors_->show();
        editorDock_->hide();
    } else {
        editors_->setParent(editorDock_);
        editorDock_->setWidget(editors_);
        editorDock_->setVisible(project_.mode == 0);
        if (auto* plot = dynamic_cast<PlotWidget*>(views_->currentWidget())) {
            for(auto* action:plotBar_->actions())if(action->objectName()=="layoutProjectionAction")action->setVisible(plot->view==View::Layout);
            plotBar_->setParent(plot);
            plotBar_->setGeometry(0, 0, plot->width(), 29);
            plotBar_->show();
            plotBar_->raise();
            QSignalBlocker blocker(scaleBox_);
            scaleBox_->setValue(plot->zoom);
        }
    }
}
void Window::showEditor() {
    if (editorPage_)
        views_->setCurrentWidget(editorPage_);
}
void Window::filterTree() {
    const QString needle = treeSearch_->text().trimmed();
    std::function<bool(QTreeWidgetItem*)> apply = [&](QTreeWidgetItem* item) {
        bool found = needle.isEmpty() || item->text(0).contains(needle, Qt::CaseInsensitive) ||
                     item->text(1).contains(needle, Qt::CaseInsensitive);
        for (int i = 0; i < item->childCount(); ++i)
            found = apply(item->child(i)) || found;
        item->setHidden(!found);
        if (found && !needle.isEmpty())
            item->setExpanded(true);
        return found;
    };
    for (int i = 0; i < tree_->topLevelItemCount(); ++i)
        apply(tree_->topLevelItem(i));
}
void Window::editCoating() {
    const bool scene = project_.mode != 0;
    const size_t index = size_t(selected_);
    if (index >= (scene ? project_.scene.objects.size() : project_.system.surfaces.size())) {
        QMessageBox::information(this, "Покрытие", "Выберите оптический элемент в навигаторе.");
        return;
    }
    const auto revision = revision_;
    const auto* surface = scene ? nullptr : &project_.system.surfaces[index];
    const auto* object = scene ? &project_.scene.objects[index] : nullptr;
    const auto original = scene ? object->coating : surface->coating;
    const bool mirror = scene ? object->kind == ObjectKind::Mirror || object->interaction == Interaction::Reflect
                              : surface->kind == SurfaceKind::Mirror;
    const bool allowsFilm = scene ? object->kind != ObjectKind::Detector && object->interaction != Interaction::Absorb &&
                                   object->interaction != Interaction::Diffuse
                                 : surface->kind != SurfaceKind::Stop && !surface->coordinateOnly &&
                                   surface->idealFocalLength == 0;
    const bool allowsPolarizer = !scene && !mirror && !surface->coordinateOnly && surface->idealFocalLength == 0;
    QDialog dialog(this);
    dialog.setObjectName("filmCoatingDialog");
    dialog.setWindowTitle("Покрытие — " + str(scene ? object->name : surface->name));
    auto* layout = new QVBoxLayout(&dialog);
    auto* note = new QLabel(scene && !mirror
        ? "Слои идут снаружи к материалу тела. При выходе луч видит обратный порядок."
        : "Укажите слои в порядке встречи с лучом. Последний слой прилегает к основанию.");
    note->setWordWrap(true);
    layout->addWidget(note);
    auto* table = new QTableWidget;
    configureTable(table, {"Материал", "Толщина, нм", "Поглощение κ"});
    table->setObjectName("filmLayerTable");
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    layout->addWidget(table);
    auto append = [&](const FilmLayer& layer) {
        const int row = table->rowCount();
        table->insertRow(row);
        auto* glass = new QComboBox(table);
        for (const auto& m : project_.catalog.materials) glass->addItem(str(m.name));
        glass->model()->sort(0);
        glass->setCurrentText(str(layer.material));
        table->setCellWidget(row, 0, glass);
        table->setItem(row, 1, new QTableWidgetItem(QString::number(layer.thicknessNm, 'g', 17)));
        table->setItem(row, 2, new QTableWidgetItem(QString::number(layer.extinction, 'g', 17)));
        table->setCurrentCell(row, 1);
    };
    for (const auto& layer : original.layers) append(layer);
    auto* layerButtons = new QHBoxLayout;
    auto* add = new QPushButton("Добавить слой");
    add->setObjectName("addFilmLayerButton");
    auto* remove = new QPushButton("Удалить слой");
    layerButtons->addWidget(add);
    layerButtons->addWidget(remove);
    layerButtons->addStretch();
    layout->addLayout(layerButtons);
    add->setEnabled(allowsFilm);
    connect(add, &QPushButton::clicked, &dialog, [&] {
        if (table->rowCount() < int(maximumFilmLayers)) append({"N-BK7", 100, 0});
    });
    connect(remove, &QPushButton::clicked, &dialog, [table] {
        if (table->currentRow() >= 0) table->removeRow(table->currentRow());
    });

    auto* form = new QFormLayout;
    layout->addLayout(form);
    auto* reflectivity = spin(scene ? object->reflectivity : surface->reflectivity, 0, 1, 9);
    const double originalReflection = scene ? object->reflectivity : surface->reflectivity;
    form->addRow("Коэффициент отражения R", reflectivity);
    auto* active = new QCheckBox("Линейный поляризатор");
    active->setObjectName("coatingPolarizerCheck");
    const auto polarizer = original.polarizer.value_or(LinearPolarizer{});
    active->setEnabled(allowsPolarizer);
    active->setChecked(original.polarizer.has_value());
    auto* angle = spin(polarizer.angleDegrees, -360, 360, 8);
    auto* leakage = spin(polarizer.leakage, 0, 1, 10);
    const double displayedAngle = angle->value(), displayedLeakage = leakage->value();
    for (auto* value : {angle, leakage}) {
        value->setEnabled(active->isChecked());
        connect(active, &QCheckBox::toggled, value, &QWidget::setEnabled);
    }
    if (allowsPolarizer || original.polarizer) {
        form->addRow(active);
        form->addRow("Ось от локальной X к Y, °", angle);
        form->addRow("Пропускание поперёк оси", leakage);
    } else {
        for (auto* widget : {static_cast<QWidget*>(active), static_cast<QWidget*>(angle), static_cast<QWidget*>(leakage)}) {
            widget->setParent(&dialog);
            widget->hide();
        }
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Применить");
    buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
    layout->addWidget(buttons);
    const double displayedReflection = reflectivity->value();
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            if (revision != revision_) throw std::invalid_argument("Проект изменился. Откройте редактор заново.");
            Coating coating;
            for (int row = 0; row < table->rowCount(); ++row) {
                bool thicknessOk, extinctionOk;
                const double thickness = uiNumber(table->item(row, 1)->text(), &thicknessOk);
                const double extinction = uiNumber(table->item(row, 2)->text(), &extinctionOk);
                if (!thicknessOk || !extinctionOk)
                    throw std::invalid_argument("Проверьте числа в слое " + std::to_string(row + 1));
                const auto* glass = qobject_cast<QComboBox*>(table->cellWidget(row, 0));
                coating.layers.push_back({glass->currentText().toStdString(), thickness, extinction});
            }
            if (active->isChecked()) {
                coating.polarizer = LinearPolarizer{
                    angle->value() == displayedAngle ? polarizer.angleDegrees : angle->value(),
                    leakage->value() == displayedLeakage ? polarizer.leakage : leakage->value()};
            }
            auto candidate = project_;
            auto assign = [&](auto& element) {
                element.coating = std::move(coating);
                element.reflectivity = reflectivity->value() == displayedReflection ? originalReflection : reflectivity->value();
            };
            if (scene) assign(candidate.scene.objects[index]);
            else assign(candidate.system.surfaces[index]);
            validateProject(candidate);
            checkpoint();
            project_ = std::move(candidate);
            changed();
            dialog.accept();
        } catch (const std::exception& e) {
            QMessageBox::warning(&dialog, "Проверка покрытия", QString::fromUtf8(e.what()));
        }
    });
    dialog.resize(560, 440);
    dialog.exec();
}

void Window::editPolarization() {
    const bool scene = project_.mode != 0;
    const size_t index = size_t(std::max(0, sources_->currentRow()));
    if (scene && index >= project_.scene.sources.size()) return;
    const auto revision = revision_;
    const auto saved = scene ? project_.scene.sources[index].inputStokes : project_.system.inputStokes;
    const auto initial = saved.value_or(Vec3{});
    QDialog dialog(this);
    dialog.setObjectName("inputPolarizationDialog");
    dialog.setWindowTitle(scene ? "Поляризация — " + str(project_.scene.sources[index].name)
                                : "Поляризация входного света");
    auto* form = new QFormLayout(&dialog);
    auto* hint = new QLabel("Компоненты Стокса нормированы по мощности. Нули задают неполяризованный свет. Ось отсчёта — проекция X на плоскость луча.");
    hint->setWordWrap(true);
    hint->setMinimumWidth(360);
    form->addRow(hint);
    auto* track = new QCheckBox("Учитывать поляризацию на интерфейсах");
    track->setObjectName("trackPolarizationCheck");
    track->setChecked(saved.has_value());
    form->addRow(track);
    auto* q = spin(initial.x, -1, 1, 10);
    auto* u = spin(initial.y, -1, 1, 10);
    auto* v = spin(initial.z, -1, 1, 10);
    const Vec3 displayed{q->value(), u->value(), v->value()};
    form->addRow("Q/I", q);
    form->addRow("U/I", u);
    form->addRow("V/I", v);
    for (auto* value : {q, u, v}) {
        value->setEnabled(track->isChecked());
        connect(track, &QCheckBox::toggled, value, &QWidget::setEnabled);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Применить");
    buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            if (revision != revision_) throw std::invalid_argument("Проект изменился. Откройте редактор заново.");
            auto candidate = project_;
            auto& target = scene ? candidate.scene.sources[index].inputStokes : candidate.system.inputStokes;
            if (track->isChecked())
                target = Vec3{q->value() == displayed.x ? initial.x : q->value(),
                              u->value() == displayed.y ? initial.y : u->value(),
                              v->value() == displayed.z ? initial.z : v->value()};
            else target.reset();
            validateProject(candidate);
            checkpoint();
            project_ = std::move(candidate);
            changed();
            dialog.accept();
        } catch (const std::exception& e) {
            QMessageBox::warning(&dialog, "Проверка поляризации", QString::fromUtf8(e.what()));
        }
    });
    dialog.exec();
}

void Window::thermalFocusReport() {
    if (project_.mode) return;
    QDialog dialog(this);
    dialog.setObjectName("thermalFocusDialog");
    dialog.setWindowTitle("Температурный сдвиг фокуса");
    auto* layout = new QVBoxLayout(&dialog);
    auto* hint = new QLabel("Опорная схема при 20 °C и 101,325 кПа. Для центрированных систем со стёклами с термоданными. Давление относится к сухому воздуху.");
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* form = new QFormLayout;
    auto* from = spin(0, thermalMinimumC, thermalMaximumC, 3);
    auto* to = spin(40, thermalMinimumC, thermalMaximumC, 3);
    auto* steps = integerSpin(5, 1, 51);
    auto* pressure = spin(thermalReferenceKPa, 0, 120, 3);
    auto* expansion = spin(0, -200, 200, 4);
    form->addRow("От, °C", from);
    form->addRow("До, °C", to);
    form->addRow("Число точек", steps);
    form->addRow("Давление, кПа", pressure);
    form->addRow("ТКЛР воздушных зазоров, ppm/K", expansion);
    layout->addLayout(form);
    auto* table = new QTableWidget;
    table->setObjectName("thermalFocusTable");
    configureTable(table, {"T, °C", "λ, мкм", "n воздуха", "EFL, мм", "BFL, мм", "Фокус − экран, мм"});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(table);
    auto* message = new QLabel;
    message->setWordWrap(true);
    layout->addWidget(message);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    buttons->button(QDialogButtonBox::Close)->setText("Закрыть");
    auto* run = buttons->addButton("Рассчитать", QDialogButtonBox::ActionRole);
    auto* configurations = buttons->addButton("Термоконфигурации…", QDialogButtonBox::ActionRole);
    run->setObjectName("runThermalFocusButton");
    layout->addWidget(buttons);
    auto calculate = [&] {
        table->setRowCount(0);
        message->clear();
        try {
            std::vector<double> temperatures;
            for (int i = 0; i < steps->value(); ++i)
                temperatures.push_back(steps->value() == 1 ? from->value() :
                    std::lerp(from->value(), to->value(), double(i) / (steps->value() - 1)));
            const auto samples = thermalFocus(project_.system, project_.catalog, temperatures,
                                              pressure->value(), expansion->value());
            table->setRowCount(int(samples.size()));
            for (int row = 0; row < table->rowCount(); ++row) {
                const auto& s = samples[size_t(row)];
                const std::array values{s.temperatureC, s.wavelengthUm, s.airIndex, s.eflMm, s.bflMm, s.imageOffsetMm};
                for (int col = 0; col < int(values.size()); ++col)
                    table->setItem(row, col, new QTableWidgetItem(QString::number(values[size_t(col)], 'g', 11)));
            }
        } catch (const std::exception& e) {
            message->setText(QString::fromUtf8(e.what()));
        }
    };
    connect(run, &QPushButton::clicked, &dialog, calculate);
    connect(configurations, &QPushButton::clicked, &dialog, [this] { thermalConfigurations(); });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    calculate();
    dialog.resize(720, 520);
    dialog.exec();
}

void Window::thermalConfigurations() {
    if (project_.mode) return;
    const auto revision = revision_;
    const auto model = project_;
    std::optional<ThermalStudy> result;
    if (!editThermalStudy(this, model, result)) return;
    if (revision != revision_) {
        error(std::invalid_argument("Проект изменился. Откройте термоконфигурации заново."));
        return;
    }
    checkpoint();
    project_.thermalStudy = std::move(result);
    changed(false);
}

void Window::thermalGeometryOptimization() {
    if (project_.mode) return;
    const auto revision = revision_;
    try {
        const auto model = project_;
        auto result = editThermalGeometry(this, model);
        if (!result) return;
        if (revision != revision_)
            throw std::invalid_argument("Проект изменился. Запустите термооптимизацию заново.");
        checkpoint();
        project_ = std::move(*result);
        changed();
    } catch (const std::exception& e) {
        error(e);
    }
}

void Window::properties(int column) {
    auto* table = project_.mode ? objects_ : surfaces_;
    if (selected_ < 0 || selected_ >= table->rowCount())
        return;
    const int row = project_.mode ? selected_ : selected_ + 1;
    showEditor();
    table->setCurrentCell(row, column);
    table->scrollToItem(table->item(row, column));
    if (!project_.mode && (column == 14 || column == 11)) {
        const auto surface = project_.system.surfaces.at(selected_);
        QDialog dialog(this);
        dialog.setObjectName("surfacePropertyDialog");
        dialog.setWindowTitle(column == 14 ? "Покрытие — коэффициенты поверхности"
                                           : "Наклон и децентрировка");
        auto* form = new QFormLayout(&dialog);
        QList<QDoubleSpinBox*> values;
        const QStringList labels =
            column == 14
                ? QStringList{"Пропускание T", "Отражение R (зеркало)"}
                : QStringList{"Наклон X, °",         "Наклон Y, °",         "Наклон Z, °",
                              "Децентрировка X, мм", "Децентрировка Y, мм", "Смещение Z, мм"};
        const std::vector<double> initial =
            column == 14
                ? std::vector<double>{surface.transmission, surface.reflectivity}
                : std::vector<double>{surface.tilt.x,     surface.tilt.y,     surface.tilt.z,
                                      surface.decenter.x, surface.decenter.y, surface.decenter.z};
        for (int i = 0; i < labels.size(); ++i) {
            auto* value = spin(initial[i], column == 14 ? 0 : -1e6, column == 14 ? 1 : 1e6, 6);
            value->setObjectName(QString("surfaceProperty_%1").arg(i));
            values << value;
            form->addRow(labels[i], value);
        }
        if (column == 14)
            form->addRow(new QLabel("T применяется к пропусканию по Френелю. Спектральные покрытия "
                                    "ещё не моделируются."));
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText("Применить");
        buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() == QDialog::Accepted) {
            auto candidate = project_.system;
            auto& updated = candidate.surfaces.at(selected_);
            if (column == 14) {
                updated.transmission = values[0]->value();
                updated.reflectivity = values[1]->value();
            } else {
                updated.tilt = {values[0]->value(), values[1]->value(), values[2]->value()};
                updated.decenter = {values[3]->value(), values[4]->value(), values[5]->value()};
            }
            try { applySolves(candidate, project_.catalog); }
            catch (const std::exception& e) { error(e); return; }
            checkpoint();
            project_.system = std::move(candidate);
            changed();
        }
        return;
    }
    if (column == 3 && project_.mode) {
        bool ok = false;
        QString value =
            QInputDialog::getItem(this, "Поведение поверхности", "Взаимодействие", interactions,
                                  int(project_.scene.objects[selected_].interaction), false, &ok);
        if (ok)
            qobject_cast<QComboBox*>(table->cellWidget(row, 3))->setCurrentText(value);
    } else {
        const int count = (column == 4 || column == 7 || (!project_.mode && column == 11)) ? 3 : 1;
        QDialog dialog(this);
        dialog.setWindowTitle(column == 16  ? "Коэффициент отражения"
                              : column == 4 ? "Положение объекта"
                                            : "Наклон элемента");
        auto* form = new QFormLayout(&dialog);
        QList<QDoubleSpinBox*> values;
        for (int i = 0; i < count; ++i) {
            auto* value = spin(uiNumber(table->item(row, column + i)->text()),
                               column == 16 ? 0 : -1e6, column == 16 ? 1 : 1e6, 6);
            form->addRow(table->horizontalHeaderItem(column + i)->text(), value);
            values << value;
        }
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText("Применить");
        buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
        form->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() == QDialog::Accepted)
            for (int i = 0; i < count; ++i)
                table->item(row, column + i)->setText(num(values[i]->value()));
    }
}
void Window::sourceProperties(int column) {
    int row = std::max(0, sources_->currentRow());
    if (row >= sources_->rowCount())
        return;
    if (column == 3) {
        bool ok = false;
        auto value =
            QInputDialog::getItem(this, "Источник", "Угловое распределение", distributions,
                                  int(project_.scene.sources[row].distribution), false, &ok);
        if (ok)
            qobject_cast<QComboBox*>(sources_->cellWidget(row, column))->setCurrentText(value);
    } else {
        bool ok = false;
        double value = QInputDialog::getDouble(this, "Источник", "Мощность, Вт",
                                               project_.scene.sources[row].power, 0, 1e6, 6, &ok);
        if (ok)
            sources_->item(row, column)->setText(num(value));
    }
}
void Window::rebuildEditors() {
    building_ = true;
    // A model row can become a read-only endpoint after insertion/removal.
    // Remove its old combo widgets as well as the old item values.
    for (auto* table : {surfaces_, objects_, sources_}) {
        for (int r = 0; r < table->rowCount(); ++r)
            for (int c = 0; c < table->columnCount(); ++c)
                if (auto* widget = table->cellWidget(r, c)) {
                    widget->hide();
                    table->removeCellWidget(r, c);
                }
        table->clearContents();
    }
    auto set = [&](QTableWidget* t, int r, int c, QString value, bool editable = true) {
        auto* item = new QTableWidgetItem(value);
        if (!editable)
            item->setFlags(item->flags() & ~Qt::ItemIsEditable);
        t->setItem(r, c, item);
    };
    auto combo = [&](QTableWidget* t, int r, int c, QStringList values, int selected,
                     std::function<void(int)> fn) {
        auto* box = new QComboBox;
        box->addItems(values);
        box->setCurrentIndex(selected);
        t->setCellWidget(r, c, box);
        connect(box, &QComboBox::currentIndexChanged, this, [this, fn](int i) {
            if (!building_ && i >= 0)
                fn(i);
        });
    };
    auto glassCombo = [&](QTableWidget* t, int r, int c, const std::string& current,
                          std::function<void(std::string)> fn) {
        QStringList names;
        for (auto m : project_.catalog.materials)
            names << str(m.name);
        combo(t, r, c, names, names.indexOf(str(current)),
              [names, fn](int i) { fn(names[i].toStdString()); });
    };
    auto& s = project_.system;
    surfaces_->horizontalHeaderItem(2)->setText("Тип поверхности");
    surfaces_->horizontalHeaderItem(14)->setText(advancedSurfaces_ ? "Покрытие T" : "Покрытие");
    surfaces_->horizontalHeaderItem(11)->setText(advancedSurfaces_ ? "Rx, °" : "Перенос / наклон");
    for (int c : {8, 9, 10, 12, 13, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35})
        surfaces_->setColumnHidden(c, !advancedSurfaces_);
    surfaces_->setRowCount(s.surfaces.size() + 2);
    for (int row : {0, int(s.surfaces.size() + 1)})
        for (int col = 0; col < surfaces_->columnCount(); ++col)
            set(surfaces_, row, col, "", false);
    set(surfaces_, 0, 0, "0", false);
    set(surfaces_, 0, 1, "Объект", false);
    set(surfaces_, 0, 2, "Объект", false);
    set(surfaces_, 0, 3, "∞", false);
    set(surfaces_, 0, 4, s.objectDistance > 0 ? num(s.objectDistance) : QString("∞"), false);
    const int imageRow = s.surfaces.size() + 1;
    set(surfaces_, imageRow, 0, QString::number(imageRow), false);
    set(surfaces_, imageRow, 1, "Изображение", false);
    set(surfaces_, imageRow, 2, "Изображение", false);
    set(surfaces_, imageRow, 3, "∞", false);
    set(surfaces_, imageRow, 5, str(s.surfaces.back().material), false);
    set(surfaces_,0,6,num(s.objectSemiDiameter));set(surfaces_,imageRow,6,num(s.imageSemiDiameter));
    surfaces_->item(0,6)->setToolTip("Световой полудиаметр конечного объекта, мм; 0 — без ограничения. При объекте на бесконечности — справочное значение.");
    surfaces_->item(imageRow,6)->setToolTip("Световой полудиаметр изображения, мм; 0 — без ограничения");
    for (int r = 0; r < int(s.surfaces.size()); ++r) {
        auto& v = s.surfaces[r];
        set(surfaces_, r + 1, 0, QString::number(r + 1) + (size_t(r) == s.stop ? " ●" : ""), false);
        set(surfaces_, r + 1, 1, str(v.name));
        surfaces_->item(r+1,1)->setToolTip(v.enabled?"В расчёте":"ИСКЛЮЧЕНА из расчёта; промежуток и координаты сохранены");
        if(!v.enabled)surfaces_->item(r+1,1)->setForeground(QColor("#999999"));
        const int chosenType=v.coordinateOnly?6:v.idealFocalLength!=0?3:v.profile==SurfaceProfile::Biconic?4:v.profile==SurfaceProfile::XYPolynomial?5:int(v.kind);
        combo(surfaces_, r + 1, 2, surfaceKinds, chosenType, [this, r](int i) {
            if(i==6 && size_t(r)==project_.system.stop){rebuildEditors();status_->setText("Сначала назначьте STOP другой поверхности: разрыв координат не является апертурой");return;}
            auto candidate=project_;auto& face=candidate.system.surfaces[r];
            face.coordinateOnly=i==6;face.idealFocalLength=i==3?100:0;
            face.kind=i==1?SurfaceKind::Mirror:i==2 || i==6?SurfaceKind::Stop:SurfaceKind::Refract;
            if(i==4){face.profile=SurfaceProfile::Biconic;face.radiusX=face.radius;face.conicX=face.conic;face.rotationRadius=0;face.asphere={};face.oddAsphere={};face.xySag={};}
            else if(i!=1){face.profile=i==5?SurfaceProfile::XYPolynomial:SurfaceProfile::Standard;face.radiusX=face.conicX=face.rotationRadius=0;face.xySag={};}
            if(i==2 || i==3 || i==5 || i==6){face.radius=face.conic=0;face.asphere={};face.oddAsphere={};face.coating={};face.material="AIR";}
            if(i==6 && face.coordinates.mode==CoordinateMode::None)face.coordinates.mode=CoordinateMode::Relative;
            checkpoint();project_=std::move(candidate);changed();
        });
        auto* kindBox = qobject_cast<QComboBox*>(surfaces_->cellWidget(r + 1, 2));
        const bool asphere = std::any_of(v.asphere.begin(), v.asphere.end(), [](double value) { return value != 0; });
        if (kindBox && (v.coordinateOnly || v.idealFocalLength != 0 || asphere || v.profile != SurfaceProfile::Standard)) {
            const QString type = v.coordinateOnly ? "Разрыв координат" : v.idealFocalLength != 0 ? "Идеальная линза"
                : asphere ? "Чётная асфера" : v.profile == SurfaceProfile::Toroidal ? "Тороидальная"
                : v.profile == SurfaceProfile::XYPolynomial ? "XY полином" : v.profile==SurfaceProfile::Biconic?"Биконическая":"Цилиндрическая";
            kindBox->setItemText(chosenType, type);
            kindBox->setToolTip("Параметры — двойной щелчок по полудиаметру или команда «Профиль и апертура…»");
        }
        set(surfaces_, r + 1, 3, v.radius == 0 ? "∞" : num(v.radius));
        set(surfaces_, r + 1, 4, num(v.thickness));
        for (const auto& a : s.solves)
            if (a.surface == size_t(r)) {
                auto* item = surfaces_->item(r + 1, a.parameter == SolveParameter::Radius ? 3 : 4);
                item->setFlags(item->flags() & ~Qt::ItemIsEditable);
                item->setIcon(officeIcon("link"));
                item->setForeground(QColor("#245f99"));
                item->setToolTip(solveDescription(a) + "\nДвойной щелчок — изменить связь");
            }
        glassCombo(surfaces_, r + 1, 5, v.material, [this, r](std::string m) {
            checkpoint();
            project_.system.surfaces[r].material = m;
            changed();
        });
        if(v.kind==SurfaceKind::Stop || v.coordinateOnly || v.idealFocalLength!=0){
            if(auto* material=qobject_cast<QComboBox*>(surfaces_->cellWidget(r+1,5))){material->setEnabled(false);material->setToolTip("Среда сохраняется с предыдущей поверхности; этот тип её не изменяет");}
            if(auto* radius=surfaces_->item(r+1,3)){radius->setFlags(radius->flags() & ~Qt::ItemIsEditable);radius->setToolTip("Радиус не применяется к плоской диафрагме, paraxial и разрыву координат");}
        }
        const double values[] = {v.semiDiameter, v.conic,        v.decenter.x, v.decenter.y,
                                 v.decenter.z,   v.tilt.x,       v.tilt.y,     v.tilt.z,
                                 v.transmission, v.reflectivity, v.asphere[0], v.asphere[1],
                                 v.asphere[2],   v.asphere[3]};
        for (int c = 6; c < 20; ++c)
            set(surfaces_, r + 1, c, num(values[c - 6]));
        for (int c = 20; c < 36; ++c)
            set(surfaces_, r + 1, c, num(c < 26 ? v.asphere[c - 16] : v.oddAsphere[c - 26]));
        if (!advancedSurfaces_) {
            set(surfaces_, r + 1, 14,
                v.transmission == 1 && v.reflectivity == 1
                    ? QString("—")
                    : QString("T %1 / R %2").arg(num(v.transmission), num(v.reflectivity)),
                false);
            set(surfaces_, r + 1, 11,
                v.tilt.norm2() + v.decenter.norm2() < 1e-20
                    ? QString("—")
                    : QString("%1/%2/%3° · Δ %4/%5/%6 мм")
                          .arg(num(v.tilt.x), num(v.tilt.y), num(v.tilt.z),
                               num(v.decenter.x), num(v.decenter.y), num(v.decenter.z)),
                false);
            surfaces_->item(r + 1, 14)->setToolTip("Двойной щелчок — коэффициенты T/R");
            surfaces_->item(r + 1, 11)->setToolTip(QString("Порядок: %1. Двойной щелчок — значения; порядок операций — в настройках профиля и апертуры.").arg(v.poseOrder==CoordinateOrder::TranslateThenTilt?"Перенос → Наклон":"Наклон → Перенос"));
        }
        if (size_t(r) == s.stop)
            for (int c = 0; c < 20; ++c)
                if (surfaces_->item(r + 1, c))
                    surfaces_->item(r + 1, c)->setBackground(QColor("#d7e9f8"));
    }
    auto& scene = project_.scene;
    objects_->setRowCount(scene.objects.size());
    for (int r = 0; r < int(scene.objects.size()); ++r) {
        auto& o = scene.objects[r];
        set(objects_, r, 0, QString::number(r + 1), false);
        set(objects_, r, 1, str(o.name));
        combo(objects_, r, 2, objectKinds, int(o.kind), [this, r](int i) {
            checkpoint();
            project_.scene.objects[r].kind = ObjectKind(i);
            changed();
        });
        combo(objects_, r, 3, interactions, int(o.interaction), [this, r](int i) {
            checkpoint();
            project_.scene.objects[r].interaction = Interaction(i);
            changed();
        });
        double values[] = {o.pose.position.x, o.pose.position.y, o.pose.position.z, o.pose.tilt.x,
                           o.pose.tilt.y,     o.pose.tilt.z,     o.size.x,          o.size.y,
                           o.size.z,          o.radius1,         o.radius2};
        for (int c = 4; c < 15; ++c)
            set(objects_, r, c, num(values[c - 4]));
        glassCombo(objects_, r, 15, o.material, [this, r](std::string m) {
            checkpoint();
            project_.scene.objects[r].material = m;
            changed();
        });
        set(objects_, r, 16, num(o.reflectivity));
        set(objects_, r, 17, QString::number(o.nx));
        set(objects_, r, 18, QString::number(o.ny));
    }
    sources_->setRowCount(scene.sources.size());
    for (int r = 0; r < int(scene.sources.size()); ++r) {
        auto& s = scene.sources[r];
        set(sources_, r, 0, QString::number(r + 1), false);
        set(sources_, r, 1, str(s.name));
        combo(sources_, r, 2, shapes, int(s.shape), [this, r](int i) {
            checkpoint();
            project_.scene.sources[r].shape = SourceShape(i);
            changed();
        });
        combo(sources_, r, 3, distributions, int(s.distribution), [this, r](int i) {
            checkpoint();
            project_.scene.sources[r].distribution = Distribution(i);
            changed();
        });
        double values[] = {s.pose.position.x, s.pose.position.y, s.pose.position.z, s.pose.tilt.x,
                           s.pose.tilt.y,     s.pose.tilt.z,     s.width,           s.height,
                           s.coneAngle,       s.power,           s.wavelength};
        for (int c = 4; c < 15; ++c)
            set(sources_, r, c, num(values[c - 4]));
    }
    while (editors_->count())
        editors_->removeTab(0);
    if (project_.mode == 0)
        editors_->addTab(surfaces_, "Поверхности");
    else {
        editors_->addTab(objects_, "Редактор объектов");
        editors_->addTab(sources_, "Редактор источников");
    }
    editors_->tabBar()->setVisible(project_.mode != 0);
    fieldBox_->clear();
    for (auto field : s.fields)
        fieldBox_->addItem(QString("%1 %3 / %2 %3").arg(field.x).arg(field.y).arg(QString::fromUtf8(fieldUnit(s.fieldType))));
    field_ = std::clamp(field_, 0, int(s.fields.size()) - 1);
    fieldBox_->setCurrentIndex(field_);
    int detector = detectorBox_->currentIndex();
    detectorBox_->clear();
    for (auto& o : scene.objects)
        if (o.kind == ObjectKind::Detector)
            detectorBox_->addItem(str(o.name));
    detectorBox_->setCurrentIndex(std::max(0, detector));
    building_ = false;
}
void Window::rebuildTree() {
    building_ = true;
    QSet<QString> expanded;
    QTreeWidgetItemIterator before(tree_);
    while (*before) {
        if ((*before)->isExpanded())
            expanded.insert((*before)->text(0));
        ++before;
    }
    tree_->clear();
    auto node = [&](QTreeWidgetItem* parent, QString name, QString value = QString(),
                    QString icon = QString("folder")) {
        auto* item = new QTreeWidgetItem(parent, {name, value, "", ""});
        item->setIcon(0, officeIcon(icon));
        item->setIcon(2, officeIcon("eye"));
        item->setIcon(3, officeIcon("circle"));
        item->setToolTip(0, name);
        item->setToolTip(1, value);
        item->setToolTip(2, "Видимость в окне схемы; расчёт не меняется");
        item->setToolTip(3, "Выбранный элемент");
        return item;
    };
    auto vector = [](Vec3 v, QString unit) {
        return QString("%1; %2; %3 %4").arg(num(v.x), num(v.y), num(v.z), unit);
    };
    auto* root = new QTreeWidgetItem(
        tree_, {str(project_.mode ? project_.scene.name : project_.system.name), "", "", ""});
    root->setIcon(0, officeIcon("editor"));
    auto font = root->font(0);
    font.setBold(true);
    root->setFont(0, font);
    if (!project_.mode) {
        auto& s = project_.system;
        auto* params = node(root, "Параметры системы");
        const auto origin=globalCoordinateOrigin(project_);
        node(params,"Начало глобальных координат",vector(origin,"мм (исходная система)")+"; оси без поворота");
        params->setData(0, Qt::UserRole + 1, "parameters");
        node(params, usesPhysicalStop(s)?"Диаметр STOP":"Апертура", num(s.pupilDiameter) + " мм", "aperture");
        node(params, "Поля зрения", QString::number(s.fields.size()) + " поля", "field");
        node(params, "Длины волн", QString::number(s.wavelengths.size()) + " волны", "wave");
        node(params, "Поляризация на входе", s.inputStokes
            ? vector(*s.inputStokes, {}) : "неполяризованный свет", "polarization");
        node(params, "Среда", "опорные условия", "thermo");
        auto* surfaces = node(root, "Поверхности", QString::number(s.surfaces.size() + 2) + " шт.");
        node(surfaces, "0 Объект", s.objectDistance > 0 ? num(s.objectDistance) + " мм" : "∞",
             "circle");
        for (size_t i = 0; i < s.surfaces.size(); ++i) {
            auto& v = s.surfaces[i];
            auto* item =
                node(surfaces,
                     QString::number(i + 1) + " " + str(v.name) + (i == s.stop ? " (STOP)" : ""),
                     "R " + (v.radius == 0 ? QString("∞") : num(v.radius)),
                     i == s.stop                     ? "stop"
                     : v.kind == SurfaceKind::Mirror ? "mirror"
                                                     : "lens");
            item->setData(0, Qt::UserRole, int(i));
            node(item, "Радиус кривизны", v.radius == 0 ? QString("∞") : num(v.radius) + " мм",
                 "circle");
            node(item, "Толщина", num(v.thickness) + " мм", "editor");
            node(item, "Материал", str(v.material), "material");
            node(item, "Свет. полудиаметр", num(v.semiDiameter) + " мм", "aperture");
            node(item, "Покрытие", v.coating.empty()
                ? QString("T %1; R %2").arg(num(v.transmission), num(v.reflectivity))
                : QString("Слоёв %1%2").arg(v.coating.layers.size())
                    .arg(v.coating.polarizer ? " · поляризатор" : ""), "coating");
            node(item, "Наклон / децентр.", vector(v.tilt, "°") + " / " + vector(v.decenter, "мм"),
                 "tilt");
            if(v.profile!=SurfaceProfile::Standard || v.aperture.shape!=ApertureShape::Circle || v.aperture.obscuration!=0)node(item,"Профиль / апертура",QString("%1 / %2 · экран %3 мм").arg(int(v.profile)).arg(int(v.aperture.shape)).arg(v.aperture.obscuration),"aperture");
            if(v.coordinates.mode!=CoordinateMode::None)node(item,"Локальная система",QString("CB · режим %1 · возврат %2").arg(int(v.coordinates.mode)).arg(v.coordinates.reference<0?QString("глобальная"):QString::number(v.coordinates.reference+1)),"tilt");
            if (hidden_.contains(int(i)))
                item->setIcon(2, officeIcon("hidden"));
            if (int(i) == selected_) {
                tree_->setCurrentItem(item);
                item->setIcon(3, officeIcon("field"));
            }
        }
        QString imagePosition;
        try { imagePosition = hasCoordinates(s)?vector(sequentialFrames(s,project_.catalog).image.position-globalCoordinateOrigin(project_),"мм (мир)"):"Z " + num(s.imageZ(project_.catalog)-globalCoordinateOrigin(project_).z) + " мм"; }
        catch (const std::exception&) { imagePosition = "Ошибка связи параметров"; }
        node(surfaces, QString::number(s.surfaces.size() + 1) + " Изображение", imagePosition, "image");
        auto* rays = node(root, "Лучи", QString::number(s.fields.size()) + " пучка");
        for (size_t i = 0; i < s.fields.size(); ++i) {
            auto* field =
                node(rays, QString("Пучок поля %1 %2").arg(s.fields[i].y).arg(QString::fromUtf8(fieldUnit(s.fieldType))), QString::number(std::clamp(project_.workspace["layoutRays"].toInt(13),3,101))+" лучей", "fan");
            node(field, "Тип сетки", "меридиональный срез", "grid");
            node(field, "Число лучей", "13", "rays");
            node(field, "Цвет отображения",
                 i == 0   ? "синий"
                 : i == 1 ? "зелёный"
                          : "красный",
                 "wave");
        }
    } else {
        auto& s = project_.scene;
        auto* params = node(root, "Параметры расчёта");
        params->setData(0, Qt::UserRole + 1, "parameters");
        node(params, "Лучей на анализ", QString::number(s.rayCount), "editor");
        node(params, "Предел сегментов", QString::number(s.maxSegments), "editor");
        node(params, "Поляризация", "задаётся по источникам", "polarization");
        auto* coordinates = node(root, "Системы координат", "глобальная");
        node(coordinates, "Начало X/Y/Z", "0; 0; 0 мм", "axes");
        auto* srcs = node(root, "Источники", QString::number(s.sources.size()) + " шт.");
        for (size_t i = 0; i < s.sources.size(); ++i) {
            auto& src = s.sources[i];
            auto* source = node(srcs, str(src.name), num(src.power) + " Вт", "source");
            source->setData(0, Qt::UserRole + 2, int(i));
            node(source, "Положение X/Y/Z", vector(src.pose.position, "мм"), "axes");
            node(source, "Наклон X/Y/Z", vector(src.pose.tilt, "°"), "tilt");
            node(source, "Распределение", distributions[int(src.distribution)], "source");
            node(source, "Мощность", num(src.power) + " Вт", "source");
            if (src.inputStokes) node(source, "Q/I, U/I, V/I", vector(*src.inputStokes, {}), "polarization");
            node(source, "Лучей на схеме", QString::number(s.displayRays), "rays");
        }
        size_t count = std::count_if(s.objects.begin(), s.objects.end(),
                                     [](const auto& o) { return o.kind == ObjectKind::Detector; });
        auto* objects = node(root, "Объекты", QString::number(s.objects.size() - count) + " шт.");
        auto* detectors = node(root, "Детекторы", QString::number(count) + " шт.");
        const QStringList icons = {"lens",     "mirror",   "sphere", "box",
                                   "cylinder", "detector", "prism"};
        for (size_t i = 0; i < s.objects.size(); ++i) {
            auto& o = s.objects[i];
            bool detector = o.kind == ObjectKind::Detector;
            auto* item =
                node(detector ? detectors : objects, str(o.name),
                     detector ? QString("%1×%2").arg(o.nx).arg(o.ny)
                     : o.interaction == Interaction::Dielectric ? str(o.material)
                                                                : interactions[int(o.interaction)],
                     icons[int(o.kind)]);
            item->setData(0, Qt::UserRole, int(i));
            if (detector) {
                node(item, "Размер", num(o.size.x) + " × " + num(o.size.y) + " мм", "editor");
                node(item, "Ячеек сетки", QString("%1 × %2").arg(o.nx).arg(o.ny), "grid");
                node(item, "Регистрируется", "облучённость, Вт/мм²", "map");
            } else {
                node(item, "Положение X/Y/Z", vector(o.pose.position, "мм"), "axes");
                node(item, "Наклон X/Y/Z", vector(o.pose.tilt, "°"), "tilt");
                node(item, "Материал", str(o.material), "material");
                if (o.kind == ObjectKind::Prism)
                    node(item, "Угол вершины", num(2 * atan(o.size.x / (2 * o.size.z)) / deg) + "°",
                         "prism");
                node(item, "Отражение", "R " + num(o.reflectivity), "coating");
            if (!o.coating.empty())
                node(item, "Покрытие", QString("Слоёв %1").arg(o.coating.layers.size()), "coating");
                node(item, "Рассеяние",
                     o.interaction == Interaction::Diffuse ? "ламбертовское" : "не задано",
                     "scatter");
            }
            if (hidden_.contains(int(i)))
                item->setIcon(2, officeIcon("hidden"));
            if (int(i) == selected_) {
                tree_->setCurrentItem(item);
                item->setIcon(3, officeIcon("field"));
            }
        }
    }
    auto* analysis = node(root, "Анализ");
    for (int i = 0; i < views_->count(); ++i)
        if (auto* plot = dynamic_cast<PlotWidget*>(views_->widget(i))) {
            auto* item = node(analysis, viewName(plot->view), {},
                              plot->view == View::Detector ? "map"
                              : plot->view == View::Scene  ? "scene"
                                                           : "mtf");
            item->setData(0, Qt::UserRole + 4, int(plot->view));
        }
    analysis->setText(1, QString::number(analysis->childCount()) + " окна");
    node(root, "Материалы", QString::number(project_.catalog.materials.size()) + " записей",
         "folder");
    tree_->expandToDepth(1);
    if (project_.mode) {
        auto* src = root->child(2);
        src->setExpanded(true);
        if (src->childCount())
            src->child(0)->setExpanded(true);
    }
    QTreeWidgetItemIterator it(tree_);
    while (*it) {
        if (expanded.contains((*it)->text(0)))
            (*it)->setExpanded(true);
        ++it;
    }
    building_ = false;
    filterTree();
}
void Window::selectRow(int r) {
    selected_ = r;
    building_ = true;
    auto* t = project_.mode ? objects_ : surfaces_;
    if (r >= 0 && r < t->rowCount() && t->currentRow()!=(project_.mode?r:r+1))
        t->selectRow(project_.mode ? r : r + 1);
    QTreeWidgetItemIterator it(tree_);
    while (*it) {
        if ((*it)->data(0, Qt::UserRole).isValid() && (*it)->data(0, Qt::UserRole).toInt() == r) {
            tree_->setCurrentItem(*it);
            (*it)->setIcon(3, officeIcon("field"));
        }
        ++it;
    }
    building_ = false;
    if (results_) {
        results_->selected = r;
        updatePlots();
    }
}
void Window::addView(View v) {
    for (int i = 0; i < views_->count(); ++i)
        if (auto* p = dynamic_cast<PlotWidget*>(views_->widget(i)); p && p->view == v) {
            views_->setCurrentIndex(i);
            return;
        }
    auto* plot = new PlotWidget(v);
    if(auto* coordinates=findChild<QLabel*>("mainCursorCoordinates"))connect(plot,&PlotWidget::cursorPosition,coordinates,&QLabel::setText);
    plot->select = [this](int i) { selectRow(i); };
    plot->setData(results_);
    int i = views_->addTab(plot, viewName(v));
    auto* close = new QToolButton;
    close->setText("×");
    close->setFixedSize(14, 14);
    close->setStyleSheet("border:0;background:transparent;color:#8394a3;padding:0");
    views_->tabBar()->setTabButton(i, QTabBar::RightSide, close);
    connect(close, &QToolButton::clicked, this, [this, plot] {
        int id = views_->indexOf(plot);
        if (id >= 0)
            emit views_->tabCloseRequested(id);
    });
    connect(plot,&PlotWidget::viewChanged,this,[this,plot](double value){
        if(views_->currentWidget()==plot) {QSignalBlocker block(scaleBox_);scaleBox_->setValue(value);}
    });
    plot->setToolTip("Перетаскивание правой или средней кнопкой — сдвиг без изменения масштаба. Колесо над графиком — обе оси; над горизонтальной/вертикальной осью — только эта ось. Сброс — стандартный масштаб.");
    plot->officePresentation = true;
    views_->setCurrentIndex(i);
    if (uiReady_) rebuildTree();
}
QJsonArray Window::sequentialViewState() const {
    if (project_.mode != 0) return project_.workspace["sequentialViews"].toArray();
    QJsonArray tabs;
    for (int i = 0; i < views_->count(); ++i)
        if (const auto* plot = dynamic_cast<const PlotWidget*>(views_->widget(i))) tabs.append(int(plot->view));
    return tabs;
}
void Window::openAnalysisWindow(View view) {
    auto* dock = new AnalysisWindow(view, this);
    dock->plot()->select = [this](int i) { selectRow(i); };
    addDockWidget(Qt::RightDockWidgetArea, dock);
    dock->setFloating(true);
    dock->resize(850, 620);
    dock->show();
    dock->refresh(project_, results_, revision_);
}
void Window::updatePlots() {
    if (results_) {
        results_->hidden = hidden_;
        results_->displayRays = displayRays_->value();
    }
    for (auto* plot : findChildren<PlotWidget*>())
        if (!plot->independent) plot->setData(results_);
    for (auto* dock : findChildren<QDockWidget*>())
        if (auto* analysis = dynamic_cast<AnalysisWindow*>(dock)) analysis->refresh(project_, results_, revision_);
    if (results_ && results_->scene && !results_->scene->detectors.empty()) {
        const auto& dt = results_->scene->detectors[std::min(
            size_t(results_->detector), results_->scene->detectors.size() - 1)];
        detectorDock_->setWindowTitle("Карта облучённости — " +
                                      str(results_->project.scene.objects.at(dt.objectIndex).name));
    }
}
void Window::recalculate() {
    debounce_.stop();
    analysisCancel_->store(true);
    analysisPending_ = false;
    auto previous = results_;
    results_ = std::make_shared<Results>();
    results_->project = project_;
    results_->field = field_;
    results_->selected = selected_;
    results_->layoutRays = std::clamp(project_.workspace["layoutRays"].toInt(13),3,101);
    results_->detector = std::max(0, detectorBox_->currentIndex());
    if (previous && previous->scene) {
        results_->scene = previous->scene;
        results_->detectorStats = previous->detectorStats;
    }
    if (project_.mode == 0) {
        results_->error = "Идёт расчёт…";
        status_->setText(results_->error);
        if (analysisRunning_) {
            analysisPending_ = true;
        } else {
            analysisRunning_ = true;
            analysisCancel_ = std::make_shared<std::atomic<bool>>(false);
            analysisRevision_ = revision_;
            analysisWatcher_.setFuture(QtConcurrent::run(sequentialAnalysis, project_, field_, analysisCancel_));
        }
    } else if (!sceneBusy_)
        status_->setText(
            QString(
                "Непоследовательный · Тел %1 · Источников %2 · Лучей/ист. %3 · Сегментов ≤ %4%5")
                .arg(project_.scene.objects.size())
                .arg(project_.scene.sources.size())
                .arg(project_.scene.rayCount)
                .arg(project_.scene.maxSegments)
                .arg(results_->scene ? " · Расчёт сохранён в памяти" : " · Готов к расчёту"));
    if (project_.mode == 1) {
        auto errors = project_.scene.validate(project_.catalog);
        if (!errors.empty()) {
            results_->error = str(errors.front());
            status_->setText(results_->error);
        }
    }
    updatePlots();
}
void Window::editSurface(int r, int c) {
    const int tableRow = r;
    if(!building_ && c==6 && (r==0 || r==int(project_.system.surfaces.size()+1))) {
        bool ok=false;const double value=uiNumber(surfaces_->item(r,c)->text(),&ok);
        if(!ok || value<0){rebuildEditors();return;}checkpoint();
        (r==0?project_.system.objectSemiDiameter:project_.system.imageSemiDiameter)=value;changed(false);return;
    }
    --r;
    if (building_ || r < 0 || r >= int(project_.system.surfaces.size()) || c == 0 || c == 2 ||
        c == 5)
        return;
    auto* item = surfaces_->item(tableRow, c);
    if (!item)
        return;
    if ((c == 3 || c == 4) && isSolved(project_.system,
            c == 3 ? SolveParameter::Radius : SolveParameter::Thickness, size_t(r))) {
        rebuildEditors();
        return;
    }
    auto candidate = project_.system.surfaces[r];
    if (c == 1)
        candidate.name = item->text().toStdString();
    else {
        bool ok = true;
        double v = c == 3 && item->text().trimmed() == "∞" ? 0 : uiNumber(item->text(), &ok);
        if (!ok || !std::isfinite(v)) {
            rebuildEditors();
            return;
        }
        double* dst = nullptr;
        switch (c) {
        case 3:
            dst = &candidate.radius;
            break;
        case 4:
            dst = &candidate.thickness;
            break;
        case 6:
            dst = &candidate.semiDiameter;
            break;
        case 7:
            dst = &candidate.conic;
            break;
        case 8:
            dst = &candidate.decenter.x;
            break;
        case 9:
            dst = &candidate.decenter.y;
            break;
        case 10:
            dst = &candidate.decenter.z;
            break;
        case 11:
            dst = &candidate.tilt.x;
            break;
        case 12:
            dst = &candidate.tilt.y;
            break;
        case 13:
            dst = &candidate.tilt.z;
            break;
        case 14:
            dst = &candidate.transmission;
            break;
        case 15:
            dst = &candidate.reflectivity;
            break;
        default:
            if (c >= 16 && c < 26)
                dst = &candidate.asphere[c - 16];
            if (c >= 26 && c < 36) dst = &candidate.oddAsphere[c - 26];
        }
        if (!dst)
            return;
        *dst = v;
    }
    auto system = project_.system;
    system.surfaces[r] = candidate;
    try { applySolves(system, project_.catalog); }
    catch (const std::exception& e) { rebuildEditors(); error(e); return; }
    checkpoint();
    project_.system = std::move(system);
    changed(false);
    rebuildTree();
}
void Window::solveParameter(int column) {
    if (selected_ < 0 || selected_ >= int(project_.system.surfaces.size())) return;
    const auto revision = revision_;
    SolveEditor dialog(project_, size_t(selected_), column == 3 ? SolveParameter::Radius : SolveParameter::Thickness, this);
    if (dialog.exec() == QDialog::Accepted) {
        if (revision != revision_) {
            error(std::runtime_error("Система изменилась, пока открыт редактор связи. Откройте его заново."));
            return;
        }
        checkpoint();
        project_.system = dialog.system();
        changed();
    }
}
void Window::editObject(int r, int c) {
    if (building_ || r < 0 || r >= int(project_.scene.objects.size()) || c == 0 || c == 2 ||
        c == 3 || c == 15)
        return;
    auto* item = objects_->item(r, c);
    if (!item)
        return;
    auto o = project_.scene.objects[r];
    if (c == 1)
        o.name = item->text().toStdString();
    else {
        bool ok;
        double v = uiNumber(item->text(), &ok);
        if (!ok || !std::isfinite(v)) {
            rebuildEditors();
            return;
        }
        double* dst = nullptr;
        switch (c) {
        case 4:
            dst = &o.pose.position.x;
            break;
        case 5:
            dst = &o.pose.position.y;
            break;
        case 6:
            dst = &o.pose.position.z;
            break;
        case 7:
            dst = &o.pose.tilt.x;
            break;
        case 8:
            dst = &o.pose.tilt.y;
            break;
        case 9:
            dst = &o.pose.tilt.z;
            break;
        case 10:
            dst = &o.size.x;
            break;
        case 11:
            dst = &o.size.y;
            break;
        case 12:
            dst = &o.size.z;
            break;
        case 13:
            dst = &o.radius1;
            break;
        case 14:
            dst = &o.radius2;
            break;
        case 16:
            dst = &o.reflectivity;
            break;
        case 17:
        case 18:
            if (v < 1 || v > 512 || std::floor(v) != v) {
                rebuildEditors();
                return;
            }
            if (c == 17)
                o.nx = int(v);
            else
                o.ny = int(v);
            break;
        }
        if (dst)
            *dst = v;
    }
    checkpoint();
    project_.scene.objects[r] = o;
    changed(false);
    rebuildTree();
}
void Window::editSource(int r, int c) {
    if (building_ || r < 0 || r >= int(project_.scene.sources.size()) || c == 0 || c == 2 || c == 3)
        return;
    auto* item = sources_->item(r, c);
    if (!item)
        return;
    auto src = project_.scene.sources[r];
    if (c == 1)
        src.name = item->text().toStdString();
    else {
        bool ok;
        double v = uiNumber(item->text(), &ok);
        if (!ok || !std::isfinite(v)) {
            rebuildEditors();
            return;
        }
        double* dst = nullptr;
        switch (c) {
        case 4:
            dst = &src.pose.position.x;
            break;
        case 5:
            dst = &src.pose.position.y;
            break;
        case 6:
            dst = &src.pose.position.z;
            break;
        case 7:
            dst = &src.pose.tilt.x;
            break;
        case 8:
            dst = &src.pose.tilt.y;
            break;
        case 9:
            dst = &src.pose.tilt.z;
            break;
        case 10:
            dst = &src.width;
            break;
        case 11:
            dst = &src.height;
            break;
        case 12:
            dst = &src.coneAngle;
            break;
        case 13:
            dst = &src.power;
            break;
        case 14:
            dst = &src.wavelength;
            break;
        }
        if (dst)
            *dst = v;
    }
    checkpoint();
    project_.scene.sources[r] = src;
    changed(false);
    rebuildTree();
}
bool Window::addSurface() {
    auto candidate = project_;
    Surface s;
    auto& surfaces = candidate.system.surfaces;
    const size_t count = surfaces.size();
    size_t at = std::clamp(selected_ + 1, 0, int(surfaces.size()));
    surfaces.insert(surfaces.begin() + at, s);
    reindexOptimization(candidate, at, 0, 1);
    std::vector<size_t> map(count + 1);
    for (size_t i = 0; i <= count; ++i) map[i] = i < at ? i : i + 1;
    if (at <= candidate.system.stop) ++candidate.system.stop;
    try { reindexStudies(candidate,map); reindexSolves(candidate.system, map, candidate.catalog); }
    catch (const std::exception& e) { error(e); return false; }
    checkpoint();
    project_ = std::move(candidate);
    selected_ = int(at);
    changed();
    return true;
}
void Window::addLens() {
    auto candidate = project_;
    auto& surfaces = candidate.system.surfaces;
    const size_t count = surfaces.size();
    Surface front, back;
    front.name = "Линза · передняя";
    front.radius = 50;
    front.thickness = 5;
    front.material = "N-BK7";
    back.name = "Линза · задняя";
    back.radius = -50;
    back.thickness = 20;
    size_t at = std::clamp(selected_ + 1, 0, int(surfaces.size()));
    surfaces.insert(surfaces.begin() + at, {front, back});
    reindexOptimization(candidate, at, 0, 2);
    std::vector<size_t> map(count + 1);
    for (size_t i = 0; i <= count; ++i) map[i] = i < at ? i : i + 2;
    if (at <= candidate.system.stop) candidate.system.stop += 2;
    try { reindexStudies(candidate,map); reindexSolves(candidate.system, map, candidate.catalog); }
    catch (const std::exception& e) { error(e); return; }
    checkpoint();
    project_ = std::move(candidate);
    selected_ = int(at);
    changed();
}
void Window::moveSurface(int step) {
    auto candidate = project_;
    auto& s = candidate.system;
    int to = selected_ + step;
    if (selected_ < 0 || to < 0 || to >= int(s.surfaces.size()))
        return;
    std::swap(s.surfaces[selected_], s.surfaces[to]);
    if (candidate.optimization)
        for (auto& v : candidate.optimization->variables)
            if (v.parameter != VariableParameter::Defocus) {
                if (v.surface == size_t(selected_)) v.surface = size_t(to);
                else if (v.surface == size_t(to)) v.surface = size_t(selected_);
            }
    if(candidate.optimization) {
        const auto mapped=[&](size_t i){return i==size_t(selected_) ? size_t(to) : i==size_t(to) ? size_t(selected_) : i;};
        auto& operands=candidate.optimization->operands;
        std::erase_if(operands,[&](const auto& o){return o.kind==MeritKind::EdgeThickness && mapped(o.surface+1)!=mapped(o.surface)+1;});
        for(auto& o:operands)if(o.kind==MeritKind::EdgeThickness)o.surface=mapped(o.surface);
    }
    reindexOptimization(candidate, 0, 0, 0);
    std::vector<size_t> map(s.surfaces.size() + 1);
    for (size_t i = 0; i < map.size(); ++i) map[i] = i;
    std::swap(map[selected_], map[to]);
    if (s.stop == size_t(selected_))
        s.stop = to;
    else if (s.stop == size_t(to))
        s.stop = selected_;
    try { reindexStudies(candidate,map); reindexSolves(s, map, candidate.catalog); }
    catch (const std::exception& e) { error(e); return; }
    checkpoint();
    project_ = std::move(candidate);
    selected_ = to;
    changed();
}
void Window::removeRow() {
    if (project_.mode == 0) {
        auto candidate = project_;
        auto& s = candidate.system;
        if (s.surfaces.size() <= 1 || selected_ < 0 || selected_ >= int(s.surfaces.size()))
            return;
        const size_t count = s.surfaces.size();
        s.surfaces.erase(s.surfaces.begin() + selected_);
        reindexOptimization(candidate, size_t(selected_), 1, 0);
        std::vector<size_t> map(count + 1);
        for (size_t i = 0; i <= count; ++i)
            map[i] = i < size_t(selected_) ? i : i == size_t(selected_) ? SIZE_MAX : i - 1;
        if (s.stop > size_t(selected_))
            --s.stop;
        s.stop = std::min(s.stop, s.surfaces.size() - 1);
        try { reindexStudies(candidate,map); reindexSolves(s, map, candidate.catalog); }
        catch (const std::exception& e) { error(e); return; }
        checkpoint();
        project_ = std::move(candidate);
    } else {
        auto& objects = project_.scene.objects;
        if (objects.size() <= 1 || selected_ < 0 || selected_ >= int(objects.size()))
            return;
        checkpoint();
        objects.erase(objects.begin() + selected_);
    }
    selected_ = 0;
    changed();
}
void Window::addObject(ObjectKind kind) {
    checkpoint();
    SceneObject o;
    o.kind = kind;
    if (kind == ObjectKind::Lens)
        o.size.z = 5;
    o.name = objectKinds[int(kind)].toStdString() + " " +
             std::to_string(project_.scene.objects.size() + 1);
    o.pose.position.z = kind == ObjectKind::Detector ? 100 : 40;
    if (kind == ObjectKind::Mirror) {
        o.interaction = Interaction::Reflect;
        o.size.z = .1;
    }
    if (kind == ObjectKind::Box || kind == ObjectKind::Cylinder) {
        o.interaction = Interaction::Absorb;
    }
    if (kind == ObjectKind::Sphere)
        o.size.z = o.size.y = o.size.x;
    if (kind == ObjectKind::Prism)
        o.size = {20, 16, 10 * sqrt(3.)};
    if (kind == ObjectKind::Detector) {
        o.size = {40, 40, .1};
        o.material = "AIR";
    }
    project_.scene.objects.push_back(o);
    selected_ = int(project_.scene.objects.size() - 1);
    changed();
}
void Window::addSource(SourceShape shape) {
    checkpoint();
    Source s;
    s.shape = shape;
    s.name =
        shapes[int(shape)].toStdString() + " " + std::to_string(project_.scene.sources.size() + 1);
    project_.scene.sources.push_back(s);
    changed();
    editors_->setCurrentIndex(1);
}
void Window::autofocus(bool allFields) {
    try {
        auto candidate = project_.system;
        const int criterion=project_.workspace.value("focusCriterion").toInt();
        optics::focusByCriterion(candidate,project_.catalog,criterion,allFields);
        checkpoint();
        project_.system = candidate;
        const QStringList labels={"Минимум RMS пятна","Параксиальный фокус","Минимум RMS волновой аберрации"};
        project_.workspace["lastFocus"]=QString("Последний автофокус: %1 · %2 · промежуток %3 мм").arg(labels.value(criterion),allFields?"все поля и волны":"первое поле, первичная волна").arg(candidate.surfaces.back().thickness,0,'g',12);
        changed();
        recalculate();
    } catch (const std::exception& e) {
        status_->setText(QString::fromUtf8(e.what()));
        if(auto* messages=findChild<QPlainTextEdit*>("dataMessages"))messages->appendPlainText(QString::fromUtf8(e.what()));
        findChild<QDockWidget*>("messagesDock")->show();
    }
}
void Window::surfaceShape() {
    if(project_.mode || project_.system.surfaces.empty())return;
    const auto revision=revision_;const size_t index=size_t(std::clamp(selected_,0,int(project_.system.surfaces.size()-1)));
    ShapeEditor dialog(project_,index,this);if(dialog.exec()!=QDialog::Accepted)return;
    try {if(revision!=revision_)throw std::invalid_argument("Проект изменился; откройте редактор заново");checkpoint();project_.system.surfaces[index]=dialog.surface();changed();recalculate();}catch(const std::exception& e){error(e);}
}
void Window::coordinates() {
    if(project_.mode)return;
    const auto revision=revision_;
    CoordinateEditor dialog(project_,this);
    if(dialog.exec()!=QDialog::Accepted)return;
    try {
        if(revision!=revision_)throw std::invalid_argument("Проект изменился; откройте редактор координат заново");
        auto candidate=dialog.system();checkpoint();project_.system=std::move(candidate);changed();recalculate();
    }catch(const std::exception& e){error(e);}
}
void Window::designStudies(bool tolerances) {
    if(project_.mode||optimizationBusy_||sceneBusy_)return;
    const auto revision=revision_;StudyEditor editor(project_,tolerances,this);
    if(editor.exec()!=QDialog::Accepted)return;
    try{if(revision!=revision_)throw std::invalid_argument("Проект изменился; откройте редактор конфигураций заново");checkpoint();project_=editor.project();changed();recalculate();}catch(const std::exception& e){error(e);}
}
void Window::firstOrderReport() {
    try {
        QString report;
        QString title = "Дифференциальный первый порядок 4×4";
        if (project_.system.afocalImageSpace) {
            const auto scale = angularScale(project_.system, project_.catalog, project_.system.fields.at(size_t(field_)));
            const auto& m = scale.matrix;
            title = "Угловое увеличение";
            report = QString("Поле %1 · первичная длина волны\n"
                "Главный луч на выходе (X, Y), угл. мин   %2   %3\n\n"
                "Матрица углового увеличения X/Y\n%4\t%5\n%6\t%7\n")
                .arg(field_ + 1).arg(num(scale.chiefRadians.x * arcminutesPerRadian))
                .arg(num(scale.chiefRadians.y * arcminutesPerRadian))
                .arg(num(m[0]), num(m[1]), num(m[2]), num(m[3]));
        } else {
            const auto d = differentialFirstOrder(project_.system, project_.catalog,
                project_.system.wavelengths.at(project_.system.primary).um);
            report = d.afocal ? "Афокальная система: блок оптической силы близок к нулю.\n" : "Система имеет оптическую силу.\n";
            report += "Матрица (x, y, n·u, n·v): вход z=0 → локальная плоскость изображения.\n"
                      "Численные центральные производные, шаг 1e-5 мм / рад. Апертуры отключены.\n\n";
            for (size_t r = 0; r < 4; ++r) {
                for (size_t c = 0; c < 4; ++c) report += QString::number(d.matrix[4*r+c], 'g', 10) + "\t";
                report += "\n";
            }
            report += QString("\nПоказатель выходной среды: %1\nЛокальное направление опорного луча: (%2; %3; %4)\n"
                              "Матрица описывает локальную линеаризацию около опорного луча.")
                .arg(d.outputIndex).arg(d.chiefDirection.x).arg(d.chiefDirection.y).arg(d.chiefDirection.z);
        }
        auto* dialog=new QDialog(this);dialog->setObjectName("firstOrderDialog");dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setWindowTitle(title);dialog->resize(760,460);
        auto* layout=new QVBoxLayout(dialog);auto* text=new QPlainTextEdit;text->setObjectName("firstOrderText");text->setReadOnly(true);
        text->setPlainText(report);layout->addWidget(text);auto* close=new QDialogButtonBox(QDialogButtonBox::Close);layout->addWidget(close);connect(close,&QDialogButtonBox::rejected,dialog,&QDialog::close);dialog->show();
    }catch(const std::exception& e){error(e);}
}
void Window::editFields() {
    const auto revision = revision_;
    FieldEditor dialog(project_, this);
    if (dialog.exec() != QDialog::Accepted) return;
    if (revision != revision_) {
        error(std::runtime_error("Проект изменился: откройте редактор полей заново")); return;
    }
    const auto& map = dialog.mapping();
    const size_t next = size_t(field_) < map.size() ? map[size_t(field_)] : SIZE_MAX;
    checkpoint();
    project_ = dialog.project();
    field_ = next == SIZE_MAX ? 0 : int(next);
    changed();
    recalculate();
}
void Window::parameters() {
    QDialog dialog(this);
    dialog.setWindowTitle("Параметры последовательной системы");
    auto* form = new QFormLayout(&dialog);
    const auto s = project_.system;
    const auto revision = revision_;
    auto* name = new QLineEdit(str(s.name));
    form->addRow("Название", name);
    auto* type = new QComboBox;
    type->addItems({"Диаметр входного зрачка, мм", "Диафрагменное число f/#",
                    "NA объекта в воздухе (конечное сопряжение)",
                    "NA изображения в выходной среде"});
    if(usesPhysicalStop(s)){type->setItemText(0,"Диаметр физического STOP, мм");type->setEnabled(false);}
    form->addRow("Апертура", type);
    auto* aperture = spin(s.pupilDiameter, 0, 100000, 17);
    form->addRow("Значение", aperture);
    auto* distance = spin(s.objectDistance, 0, std::max(1e8, s.objectDistance), 17);
    form->addRow("Расстояние объекта, мм (0 = ∞)", distance);
    auto* defocus = spin(s.defocus, std::min(-10000., s.defocus), std::max(10000., s.defocus), 17);
    form->addRow("Дефокус, мм", defocus);
    auto* afocal = new QCheckBox("Афокальное пространство · анализ по выходным углам");
    afocal->setObjectName("parameterAfocalOutput");
    afocal->setChecked(s.afocalImageSpace);
    form->addRow(afocal);
    auto* aiming = new QComboBox;
    aiming->addItems({"Исходный режим Optical CAD", "Выключено", "Параксиальный размер STOP", "Реальный размер STOP"});
    aiming->setCurrentIndex(int(s.rayAiming));
    if (usesPhysicalStop(s)) aiming->setEnabled(false);
    form->addRow("Наведение лучей", aiming);
    const double initialAperture = aperture->value(), initialDistance = distance->value(), initialDefocus = defocus->value();
    auto* grid = integerSpin(s.pupilGrid, 3, 65);
    form->addRow("Сетка зрачка", grid);
    auto* fields = new QTextEdit; fields->setObjectName("parameterFields");
    fields->setFixedHeight(95);
    QString fs;
    for (auto f : s.fields) {
        fs += QString("%1 %2 %3").arg(f.x, 0, 'g', 17).arg(f.y, 0, 'g', 17).arg(f.weight, 0, 'g', 17);
        if (hasVignetting(f)) fs += QString(" %1 %2 %3 %4").arg(f.vux, 0, 'g', 17).arg(f.vlx, 0, 'g', 17).arg(f.vuy, 0, 'g', 17).arg(f.vly, 0, 'g', 17);
        fs += "\n";
    }
    fields->setPlainText(fs);
    auto* fieldType = new QComboBox; fieldType->setObjectName("parameterFieldType");
    fieldType->addItems({"Угол объекта, °", "Высота объекта, мм", "Параксиальная высота изображения, мм", "Реальная высота изображения, мм"});
    fieldType->setCurrentIndex(int(s.fieldType)); form->addRow("Определение поля", fieldType);
    form->addRow("Поля: X Y вес (единицы выбранного типа)\n[ VUX VLX VUY VLY ]", fields);
    auto* waves = new QTextEdit; waves->setObjectName("parameterWavelengths");
    waves->setFixedHeight(95);
    QString ws;
    for (auto w : s.wavelengths)
        ws += QString("%1 %2\n").arg(w.um, 0, 'g', 17).arg(w.weight, 0, 'g', 17);
    waves->setPlainText(ws);
    form->addRow("Волны: λ, мкм и вес", waves);
    auto* primary = integerSpin(s.primary + 1, 1, 20);
    form->addRow("Первичная волна (номер с 1)", primary);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Применить");
    buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            if (revision != revision_) throw std::invalid_argument("Проект изменился: откройте параметры заново");
            auto candidate = s;
            candidate.name = name->text().toStdString();
            candidate.fieldType = FieldType(fieldType->currentIndex());
            candidate.objectDistance = distance->value() == initialDistance ? s.objectDistance : distance->value();
            candidate.defocus = defocus->value() == initialDefocus ? s.defocus : defocus->value();
            candidate.afocalImageSpace = afocal->isChecked();
            if (candidate.afocalImageSpace) candidate.virtualImage = false;
            candidate.pupilGrid = grid->value();
            candidate.rayAiming = RayAiming(aiming->currentIndex());
            candidate.fields.clear();
            candidate.wavelengths.clear();
            std::istringstream fin(fields->toPlainText().replace(',', '.').toStdString());
            double x, y, weight;
            std::string line;
            while (std::getline(fin, line)) {
                if (line.find_first_not_of(" \t\r") == std::string::npos)
                    continue;
                std::istringstream row(line);
                if (!(row >> x >> y >> weight))
                    throw std::invalid_argument("Поля: в каждой строке нужны X Y вес");
                Field f{x, y, weight};
                row >> std::ws;
                if (!row.eof()) {
                    if (!(row >> f.vux >> f.vlx >> f.vuy >> f.vly))
                        throw std::invalid_argument("Виньетирование: после X Y веса нужны VUX VLX VUY VLY");
                    row >> std::ws;
                    if (!row.eof()) throw std::invalid_argument("Лишние значения в строке поля");
                }
                candidate.fields.push_back(f);
            }
            std::istringstream win(waves->toPlainText().replace(',', '.').toStdString());
            double w;
            while (std::getline(win, line)) {
                if (line.find_first_not_of(" \t\r") == std::string::npos)
                    continue;
                std::istringstream row(line);
                if (!(row >> w >> weight))
                    throw std::invalid_argument("Волны: в каждой строке нужны длина волны и вес");
                candidate.wavelengths.push_back({w, weight});
            }
            candidate.primary = primary->value() - 1;
            if (type->currentIndex() != 0 || aperture->value() != initialAperture)
                candidate.pupilDiameter = apertureDiameter(candidate, project_.catalog,
                    ApertureType(type->currentIndex()), aperture->value());
            applySolves(candidate, project_.catalog);
            auto edited = project_;
            edited.system = std::move(candidate);
            if (edited.optimization) {
                std::erase_if(edited.optimization->operands, [&](auto o) {
                    return o.field >= 0 && size_t(o.field) >= edited.system.fields.size();
                });
                if (edited.optimization->operands.empty()) edited.optimization.reset();
            }
            if (edited.optimization && edited.system.afocalImageSpace != s.afocalImageSpace) {
                const auto problems = edited.optimization->validate(edited.system);
                if (!problems.empty()) {
                    const auto answer = QMessageBox::question(&dialog, "План оптимизации и новый режим",
                        str(problems.front()) + "\n\nПрименить новый режим и сбросить план оптимизации?",
                        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
                    if (answer != QMessageBox::Yes) return;
                    edited.optimization.reset();
                }
            }
            validateProject(edited);
            checkpoint();
            project_ = std::move(edited);
            field_ = 0;
            changed();
            dialog.accept();
        } catch (const std::exception& e) {
            error(e);
        }
    });
    dialog.exec();
}
void Window::calculationParameters() {
    QDialog dialog(this);
    dialog.setWindowTitle("Параметры непоследовательного расчёта");
    auto* form = new QFormLayout(&dialog);
    auto& s = project_.scene;
    auto* name = new QLineEdit(str(s.name));
    auto* rays = integerSpin(s.rayCount, 1, 5000000);
    auto* display = integerSpin(s.displayRays, 0, 1000);
    auto* segments = integerSpin(s.maxSegments, 1, 500);
    auto* seed = new QLineEdit(QString::number(s.seed));
    form->addRow("Название", name);
    form->addRow("Лучей на источник", rays);
    form->addRow("Отображать траекторий", display);
    form->addRow("Предел сегментов", segments);
    form->addRow("Зерно генератора (повторяемость)", seed);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Применить");
    buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        bool ok;
        auto value = seed->text().toULongLong(&ok);
        if (!ok)
            return;
        checkpoint();
        s.name = name->text().toStdString();
        s.rayCount = rays->value();
        s.displayRays = display->value();
        s.maxSegments = segments->value();
        s.seed = value;
        changed();
        dialog.accept();
    });
    dialog.exec();
}
void Window::catalog() {
    QDialog dialog(this);
    dialog.setWindowTitle("Каталог оптических материалов");
    dialog.resize(940, 390);
    auto* layout = new QVBoxLayout(&dialog);
    auto* table = new QTableWidget;
    configureTable(table, {"Материал", "nd", "Vd", "nF", "nC", "Термоданные", "Внутр. пропускание", "Источник"});
    table->setColumnWidth(6, 155);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setRowCount(project_.catalog.materials.size());
    int r = 0;
    for (const auto& m : project_.catalog.materials) {
        auto indexAt = [&](double wavelength) -> QString {
            try { return num(m.index(wavelength)); }
            catch (const std::exception&) { return QStringLiteral("—"); }
        };
        const auto properties = materialThermalProperties(m);
        const auto& transmission = m.data.transmission;
        const QString waveRange = transmission.empty() ? QString("—") :
            QString("%1–%2 мкм").arg(num(transmission.front().wavelengthUm), num(transmission.back().wavelengthUm));
        const bool builtInThermal = properties && !m.data.thermal && !m.data.expansionPpm;
        const QString source = m.data.origin.source.empty() ? (builtInThermal ? "SCHOTT" : "—") : str(m.data.origin.source);
        const QStringList values = {str(m.name), indexAt(.5875618), num(m.vd), indexAt(.4861327),
            indexAt(.6562725), properties ? "TD и ТКЛР" : "—", waveRange, source};
        for (int c = 0; c < values.size(); ++c) table->setItem(r, c, new QTableWidgetItem(values[c]));
        auto dispersion = QString("Диапазон дисперсии %1–%2 мкм")
            .arg(num(m.minWavelength), num(m.maxWavelength));
        if (m.dispersion) dispersion += QString("\nФормула AGF %1").arg(m.dispersion->formula);
        table->item(r, 0)->setToolTip(dispersion);
        if (properties)
            table->item(r, 5)->setToolTip(QString("ТКЛР %1 ppm/К · опорная температура %2 °C")
                .arg(num(properties->expansionPpm), num(properties->index.referenceC)));
        if (!m.data.origin.sha256.empty())
            table->item(r, 7)->setToolTip("SHA-256 " + str(m.data.origin.sha256));
        ++r;
    }
    auto* search = new QLineEdit;
    search->setPlaceholderText("Поиск по названию материала");
    layout->addWidget(search);
    layout->addWidget(table);
    connect(search, &QLineEdit::textChanged, &dialog, [table](const QString& text) {
        for (int i = 0; i < table->rowCount(); ++i)
            table->setRowHidden(i, !table->item(i, 0)->text().contains(text, Qt::CaseInsensitive));
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(buttons->button(QDialogButtonBox::Close), &QPushButton::clicked, &dialog,
            &QDialog::accept);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dialog, [&] {
        int r = table->currentRow();
        if (r < 0 || selected_ < 0)
            return;
        auto m = project_.catalog.materials[r].name;
        checkpoint();
        if (project_.mode == 0 && selected_ < int(project_.system.surfaces.size()))
            project_.system.surfaces[selected_].material = m;
        else if (project_.mode == 1 && selected_ < int(project_.scene.objects.size()))
            project_.scene.objects[selected_].material = m;
        changed();
        dialog.accept();
    });
    dialog.exec();
}
void Window::manualMaterial() {
    QDialog dialog(this);
    dialog.setWindowTitle("Материал по nd и числу Аббе");
    auto* form = new QFormLayout(&dialog);
    auto* name = new QLineEdit("CUSTOM");
    auto* nd = spin(1.5, 1, 4, 7);
    auto* vd = spin(60, 0, 200);
    form->addRow("Наименование", name);
    form->addRow("nd", nd);
    form->addRow("Vd (0 = постоянный n)", vd);
    form->addRow(new QLabel("Дисперсия приближённо восстанавливается по модели Коши."));
    auto* b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(b);
    connect(b, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(b, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            Material m;
            m.name = name->text().toStdString();
            m.nd = nd->value();
            m.vd = vd->value();
            auto staged = project_.catalog;
            staged.add(m);
            checkpoint();
            project_.catalog = staged;
            changed();
            dialog.accept();
        } catch (const std::exception& e) {
            error(e);
        }
    });
    dialog.exec();
}
void Window::importCatalog() {
    auto path = QFileDialog::getOpenFileName(this, "Импорт каталога стёкол Zemax AGF", {},
                                             "AGF (*.agf *.AGF)");
    if (path.isEmpty())
        return;
    try {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.size() > 10 * 1024 * 1024)
            throw std::runtime_error("Невозможно открыть каталог");
        auto imported = importCatalogData(project_, file.readAll(), QFileInfo(path).fileName());
        checkpoint();
        project_ = std::move(imported);
        changed();
    } catch (const std::exception& e) {
        error(e);
    }
}
void Window::runScene() {
    if (sceneBusy_ || optimizationBusy_)
        return;
    auto errors = project_.scene.validate(project_.catalog);
    if (!errors.empty()) {
        QMessageBox::warning(this, "Проверка сцены", str(errors.front()));
        return;
    }
    recalculate();
    cancel_ = std::make_shared<std::atomic<bool>>(false);
    auto cancel = cancel_;
    auto scene = project_.scene;
    auto catalog = project_.catalog;
    sceneJobObsolete_ = false;
    jobRevision_ = revision_;
    sceneBusy_ = true;
    progress_->setRange(0, 0);
    progress_->show();
    status_->setText("Трассировка сцены…");
    if (auto* trace = findChild<QToolButton*>("traceSceneButton"))
        trace->setText("Остано-\nвить");
    watcher_.setFuture(QtConcurrent::run([scene, catalog, cancel] {
        return traceScene(scene, catalog, [cancel](size_t, size_t) { return !cancel->load(); });
    }));
}
void Window::optimizationSettings() {
    try {
        OptimizationEditor dialog(project_, this);
        if (dialog.exec() != QDialog::Accepted) return;
        checkpoint();
        project_.optimization = dialog.plan();
        changed(false);
    } catch (const std::exception& e) { error(e); }
}
void Window::optimize(bool configured) {
    if (project_.mode || optimizationBusy_ || sceneBusy_) return;
    if (configured && !project_.optimization) {
        optimizationSettings();
        if (!project_.optimization) return;
    }
    auto project = project_;
    if (!configured && project.system.afocalImageSpace) {
        project.optimization = defaultOptimization(project.system, project.catalog);
        configured = true;
    }
    const auto startRevision = revision_;
    optimizationCancel_ = std::make_shared<std::atomic<bool>>(false);
    auto cancel = optimizationCancel_;
    optimizationBusy_ = true;
    progress_->setRange(0, 0);
    progress_->show();
    status_->setText(configured ? "Оптимизация по заданным переменным и критериям…"
                                : "Оптимизация радиусов и положения изображения…");
    disconnect(&optimizationWatcher_, nullptr, this, nullptr);
    connect(&optimizationWatcher_, &QFutureWatcherBase::finished, this,
            [this, project, startRevision, configured, cancel] {
        progress_->hide();
        optimizationBusy_ = false;
        try {
            auto result = optimizationWatcher_.result();
            if (cancel->load() || result.second.cancelled) {
                status_->setText("Оптимизация остановлена. Система сохранена без изменений.");
                return;
            }
            if (revision_ != startRevision) {
                status_->setText("Система изменилась — результат оптимизации отброшен");
                return;
            }
            checkpoint();
            project_.system = result.first;
            changed();
            recalculate();
            QString report;
            if (configured) {
                auto initial = project.system;
                const auto& plan = *project.optimization;
                if (plan.refocus) {
                    if(plan.allFieldsFocus)optics::autofocusAllFields(initial,project.catalog,plan.pupilGrid);
                    else optics::autofocus(initial,project.catalog);
                }
                auto before = evaluateMerit(initial, project.catalog, plan);
                auto after = evaluateMerit(result.first, project.catalog, plan);
                report = QString("Безразмерная функция качества: %1 → %2\nПроверок вариантов: %3\n"
                                 "Сетка зрачка: %4 × %4; проходов: %5\n\nПеременные (до → после):\n")
                             .arg(result.second.before, 0, 'g', 10)
                             .arg(result.second.after, 0, 'g', 10)
                             .arg(result.second.evaluations).arg(plan.pupilGrid).arg(plan.iterations);
                report=QString("Алгоритм: %1; стартов: %2\nЗавершение: %3\n")
                    .arg(plan.algorithm==OptimizationAlgorithm::LevenbergMarquardt ? "DLS / Levenberg–Marquardt" : "Координатный поиск")
                    .arg(plan.starts).arg(QString::fromStdString(result.second.termination))+report;
                for (auto v : plan.variables)
                    report += QString("%1 · %2: %3 → %4 [%5…%6]\n")
                                  .arg(v.parameter == VariableParameter::Defocus ? "Система" : QString("S%1").arg(v.surface + 1))
                                  .arg(parameterName(v.parameter)).arg(variableValue(initial, v), 0, 'g', 12)
                                  .arg(variableValue(result.first, v), 0, 'g', 12)
                                  .arg(v.lower, 0, 'g', 12).arg(v.upper, 0, 'g', 12);
                report += "\nКритерии: значение до → после; цель; масштаб; вес\n";
                for (size_t i = 0; i < plan.operands.size(); ++i) {
                    auto o = plan.operands[i];
                    report += QString("%1 · %2: %3 → %4; %5; %6; %7\n")
                                  .arg(meritName(o.kind), o.field < 0 ? "все поля" : QString("поле %1").arg(o.field + 1))
                                  .arg(before.values[i], 0, 'g', 12).arg(after.values[i], 0, 'g', 12)
                                  .arg(o.target, 0, 'g', 12).arg(o.scale, 0, 'g', 12).arg(o.weight, 0, 'g', 12);
                }
                report += "\nСравнение стартов: до → после; проверок вариантов\n";
                for(size_t i=0;i<result.second.starts.size();++i) {
                    const auto& run=result.second.starts[i];
                    report+=run.valid ? QString("%1: %2 → %3; %4\n").arg(i+1).arg(run.before,0,'g',10).arg(run.after,0,'g',10).arg(run.evaluations)
                                      : QString("%1: недопустимая начальная геометрия\n").arg(i+1);
                }
                report += "\nЛучшая функция качества после проходов:\n";
                for (size_t i = 0; i < result.second.history.size(); ++i)
                    report += QString("%1: %2\n").arg(i).arg(result.second.history[i], 0, 'g', 12);
            } else {
                report = QString("RMS + штраф за изменение EFL: %1 → %2 мкм\n"
                                 "Проверок вариантов: %3\nПеременные: неплоские радиусы; автофокус после каждой попытки.")
                             .arg(result.second.before * 1000, 0, 'f', 4)
                             .arg(result.second.after * 1000, 0, 'f', 4).arg(result.second.evaluations);
            }
            auto* dialog = new QDialog(this);
            dialog->setObjectName("optimizationReportDialog");
            dialog->setWindowTitle("Результат оптимизации");
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->resize(840, 560);
            auto* layout = new QVBoxLayout(dialog);
            auto* text = new QPlainTextEdit;
            text->setObjectName("optimizationReportText");
            text->setReadOnly(true);
            text->setPlainText(report);
            layout->addWidget(text);
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
            buttons->button(QDialogButtonBox::Close)->setText("Закрыть");
            layout->addWidget(buttons);
            connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
            dialog->show();
        } catch (const std::exception& e) { error(e); }
    });
    optimizationWatcher_.setFuture(QtConcurrent::run([project, configured, cancel]() mutable {
        auto result = configured
            ? optics::optimize(project.system, project.catalog, *project.optimization,
                               [cancel](size_t, size_t, double) { return !cancel->load(); })
            : optimizeRadii(project.system, project.catalog, 12,
                            [cancel](size_t, size_t, double) { return !cancel->load(); });
        return std::make_pair(project.system, result);
    }));
}
void Window::exportDetectorStatistics() {
    if (!results_ || !results_->scene || results_->detectorStats.empty()) {
        status_->setText("Сначала рассчитайте карту детектора");
        return;
    }
    const size_t index = std::min(size_t(results_->detector), results_->detectorStats.size() - 1);
    auto path = QFileDialog::getSaveFileName(this, "Сводка выбранного детектора", {}, "CSV (*.csv)");
    if (path.isEmpty()) return;
    if (!path.endsWith(".csv", Qt::CaseInsensitive)) path += ".csv";
    auto csv = detectorStatisticsCSV(results_->scene->detectors.at(index), results_->detectorStats[index],
                                     results_->scene->launchedPower, results_->scene->cancelled);
    if(results_ && requiresFormalGeometry(results_->project.system))csv.prepend("# FORMAL SOLUTION: physically unreliable geometry\n");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(csv) != csv.size() || !file.commit()) {
        std::runtime_error e("Не удалось сохранить сводку детектора");
        error(e);
    }
}
void Window::exportCSV() {
    if (!results_)
        return;
    auto* plot = dynamic_cast<PlotWidget*>(views_->currentWidget());
    if (!plot)
        return;
    if (!project_.mode && analyzing()) {
        status_->setText("Дождитесь завершения расчёта для экспорта");
        return;
    }
    const auto view=plot->view;
    const auto snapshot=results_;
    auto path =
        QFileDialog::getSaveFileName(this, "Выгрузить " + viewName(view), {}, "CSV (*.csv)");
    if (path.isEmpty())
        return;
    if (!path.endsWith(".csv", Qt::CaseInsensitive))
        path += ".csv";
    QByteArray csv;
    auto line = [&](QString value) { csv += value.toUtf8() + "\n"; };
    const auto& d = *snapshot;
    if (view == View::Detector) {
        if (!d.scene || d.scene->detectors.empty())
            return;
        auto& dt = d.scene->detectors.at(d.detector);
        auto& object = d.project.scene.objects[dt.objectIndex];
        line("x_mm,y_mm,power_W,irradiance_W_per_mm2");
        for (int y = 0; y < dt.ny; ++y)
            for (int x = 0; x < dt.nx; ++x) {
                double watts = dt.watts[y * dt.nx + x];
                line(QString("%1,%2,%3,%4")
                         .arg((x + .5) / dt.nx * object.size.x - object.size.x / 2, 0, 'g', 14)
                         .arg((y + .5) / dt.ny * object.size.y - object.size.y / 2, 0, 'g', 14)
                         .arg(watts, 0, 'g', 14)
                         .arg(watts / dt.cellArea, 0, 'g', 14));
            }
    } else if (view == View::DetectorProfile) {
        if (!d.scene || d.detectorStats.empty()) return;
        csv = detectorProfileCSV(d.detectorStats.at(d.detector));
    } else if (view == View::Scene) {
        if (!d.scene)
            return;
        line("ray,segment,x_mm,y_mm,z_mm,source_index,wavelength_um,incoming_segment_kind");
        for (size_t r = 0; r < d.scene->paths.size(); ++r)
            for (size_t i = 0; i < d.scene->paths[r].size(); ++i) {
                auto p = d.scene->paths[r][i];
                const auto source = r < d.scene->pathSources.size()
                                        ? QString::number(d.scene->pathSources[r] + 1)
                                        : QString();
                const auto wavelength = r < d.scene->pathWavelengths.size()
                                            ? QString::number(d.scene->pathWavelengths[r], 'g', 14)
                                            : QString();
                const auto kind =
                    i && r < d.scene->pathKinds.size() && i - 1 < d.scene->pathKinds[r].size()
                        ? QString::number(d.scene->pathKinds[r][i - 1])
                        : QString();
                line(QString("%1,%2,%3,%4,%5,%6,%7,%8")
                         .arg(r)
                         .arg(i)
                         .arg(p.x, 0, 'g', 14)
                         .arg(p.y, 0, 'g', 14)
                         .arg(p.z, 0, 'g', 14)
                         .arg(source, wavelength, kind));
            }
    } else if (view == View::Fan) {
        if (!d.fanError.isEmpty())
            return;
        csv = rayFanCSV(d.fan);
    } else if (view == View::OPD || view == View::Wavefront) {
        line("pupil_x,pupil_y,OPD_mm,OPD_waves");
        for (auto p : d.wave.samples)
            line(QString("%1,%2,%3,%4")
                     .arg(p.px, 0, 'g', 14)
                     .arg(p.py, 0, 'g', 14)
                     .arg(p.opd, 0, 'g', 14)
                     .arg(p.opd * 1000 / d.wave.wavelength, 0, 'g', 14));
    } else if (view == View::MTF) {
        line(d.diffraction.pixelArcmin > 0 ? "frequency_cycles_per_arcmin,MTF_X,MTF_Y"
                                          : "frequency_lp_per_mm,MTF_X,MTF_Y");
        for (size_t i = 0; i < d.diffraction.frequency.size(); ++i)
            line(QString("%1,%2,%3")
                     .arg(d.diffraction.frequency[i], 0, 'g', 14)
                     .arg(d.diffraction.mtfX[i], 0, 'g', 14)
                     .arg(d.diffraction.mtfY[i], 0, 'g', 14));
    } else if (view == View::PSF) {
        const bool angular = d.diffraction.pixelArcmin > 0;
        line(angular ? "x_arcmin,y_arcmin,normalized_energy" : "x_um,y_um,normalized_energy");
        const double pixel = angular ? d.diffraction.pixelArcmin : d.diffraction.pixelUm;
        int n = d.diffraction.size;
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
                line(QString("%1,%2,%3")
                         .arg((x - n / 2) * pixel, 0, 'g', 14)
                         .arg((y - n / 2) * pixel, 0, 'g', 14)
                         .arg(d.diffraction.psf[y * n + x], 0, 'g', 14));
    } else if (int(view) >= 10 && int(view) <= 13) {
        auto& curve = d.curves[int(view) - 10];
        QString header = view == View::FieldCurvature ?
            (d.project.system.fieldType == FieldType::Angle ? "field_deg" : "field_mm") : "x";
        for (size_t j = 0; j < curve.y.size(); ++j)
            header += ",series_" + QString::number(j + 1);
        line(header);
        for (size_t i = 0; i < curve.x.size(); ++i) {
            QString row = QString::number(curve.x[i], 'g', 14);
            for (auto series : curve.y)
                row += "," + QString::number(series[i], 'g', 14);
            line(row);
        }
    } else if (view == View::RMS) {
        const QString fieldUnit = d.project.system.fieldType == FieldType::Angle ? "deg" : "mm";
        const bool zemax = !zemaxAnalysisWarning(d.project.workspace).isEmpty();
        line(QString("field,x_%1,y_%1,RMS_%2,valid_rays,launched_rays" + QString(zemax ? ",spot_status" : ""))
                 .arg(fieldUnit, d.angularSpots ? "arcmin" : "um"));
        const double scale = d.angularSpots ? arcminutesPerRadian : 1000;
        for (size_t i = 0; i < d.spots.size(); ++i)
            line(QString("%1,%2,%3,%4,%5,%6")
                     .arg(i + 1)
                     .arg(d.project.system.fields[i].x)
                     .arg(d.project.system.fields[i].y)
                     .arg((!zemax && d.spots[i].traceFailed()) || !std::isfinite(d.spots[i].rms)
                         ? QString() : QString::number(d.spots[i].rms * scale, 'g', 14))
                     .arg(d.spots[i].samples.size())
                     .arg(d.spots[i].launched) + (zemax ? (!std::isfinite(d.spots[i].rms) ? ",unavailable" : d.spots[i].traceFailed() ? ",partial" : ",ok") : ""));
    } else if (view == View::Layout) {
        line("field,ray,segment,x_mm,y_mm,z_mm");
        for (size_t f = 0; f < d.project.system.fields.size(); ++f)
            for (int r = -5; r <= 5; ++r) {
                auto t = trace(
                    d.project.system, d.project.catalog,
                    pupilRay(d.project.system, d.project.catalog, d.project.system.fields[f],
                             d.project.system.wavelengths[d.project.system.primary].um, 0, r / 5.),
                    !d.project.system.afocalImageSpace);
                for (size_t i = 0; i < t.points.size(); ++i) {
                    auto p = t.points[i]-globalCoordinateOrigin(d.project);
                    line(QString("%1,%2,%3,%4,%5,%6")
                             .arg(f + 1)
                             .arg(r + 5)
                             .arg(i)
                             .arg(p.x, 0, 'g', 14)
                             .arg(p.y, 0, 'g', 14)
                             .arg(p.z, 0, 'g', 14));
                }
            }
    } else {
        if (d.spots.empty())
            return;
        line(d.angularSpots ? "pupil_x,pupil_y,wavelength_um,output_x_arcmin,output_y_arcmin,power_weight"
                            : "pupil_x,pupil_y,wavelength_um,image_x_mm,image_y_mm,power_weight");
        const double scale = d.angularSpots ? arcminutesPerRadian : 1;
        for (auto p : d.spots.at(d.field).samples)
            line(QString("%1,%2,%3,%4,%5,%6")
                     .arg(p.px)
                     .arg(p.py)
                     .arg(p.wavelength, 0, 'g', 14)
                     .arg(p.image.x * scale, 0, 'g', 14)
                     .arg(p.image.y * scale, 0, 'g', 14)
                     .arg(p.power, 0, 'g', 14));
    }
    if(results_ && requiresFormalGeometry(results_->project.system))csv.prepend("# FORMAL SOLUTION: physically unreliable geometry\n");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(csv) != csv.size() || !file.commit())
        QMessageBox::warning(this, "Выгрузка", "Не удалось записать CSV");
}
bool Window::mayDiscard() {
    if (!dirty_)
        return true;
    QMessageBox dialog(QMessageBox::Question, "Несохранённый проект", "Сохранить изменения проекта?",
                       QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    dialog.button(QMessageBox::Save)->setText("Сохранить");
    dialog.button(QMessageBox::Discard)->setText("Не сохранять");
    dialog.button(QMessageBox::Cancel)->setText("Отмена");
    dialog.setDefaultButton(QMessageBox::Save);
    const auto answer = dialog.exec();
    if (answer == QMessageBox::Cancel)
        return false;
    if (answer == QMessageBox::Save) {
        save();
        return !dirty_;
    }
    return true;
}
void Window::save(bool as) {
    QString path = path_;
    if (as || path.isEmpty())
        path = QFileDialog::getSaveFileName(this, "Сохранить оптический проект", path_.isEmpty() ? lastProjectDirectory_ : path_,
                                            "Optical CAD (*.optcad)");
    if (path.isEmpty())
        return;
    if (!path.endsWith(".optcad", Qt::CaseInsensitive))
        path += ".optcad";
    try {
        project_.workspace["docks"] = QString::fromLatin1(saveState().toBase64());
        QJsonArray tabs;
        for (int i = 0; i < views_->count(); ++i)
            if (auto* p = dynamic_cast<PlotWidget*>(views_->widget(i)))
                tabs.append(int(p->view));
        project_.workspace[project_.mode ? "nonsequentialViews" : "sequentialViews"] = tabs;
        saveProject(path, project_);
        path_ = path;
        lastProjectDirectory_ = QFileInfo(path).absolutePath();
        dirty_ = false;
        setWindowTitle("Optical CAD — Оптический модуль — " + QFileInfo(path_).fileName());
    } catch (const std::exception& e) {
        error(e);
    }
}
void Window::open() {
    if (!mayDiscard())
        return;
    auto path = QFileDialog::getOpenFileName(this, "Открыть проект или оптическую схему", lastProjectDirectory_, "Оптические проекты (*.optcad *.json *.zmx *.ZMX);;Optical CAD (*.optcad);;Geopter (*.json);;Zemax (*.zmx *.ZMX)");
    if (path.isEmpty())
        return;
    try {
        Project p;
        const bool zemax=path.endsWith(".zmx",Qt::CaseInsensitive);
        const bool exchange=zemax || path.endsWith(".json",Qt::CaseInsensitive);
        if (exchange) {
            QFile input(path); if(!input.open(QIODevice::ReadOnly) || input.size()>32*1024*1024) throw std::runtime_error("Не удалось открыть файл");
            p=zemax?importZemax(input.readAll(),project_.catalog):importGeopter(input.readAll());
        } else p=loadProject(path);
        if (exchange) p.workspace["sequentialViews"] = sequentialViewState();
        setProject(std::move(p));
        lastProjectDirectory_ = QFileInfo(path).absolutePath();
        path_ = exchange ? QString() : path;
        setWindowTitle("Optical CAD — Оптический модуль — " + QFileInfo(path).fileName());
    } catch (const std::exception& e) {
        error(e);
    }
}
void Window::openExamples() {
    QDialog dialog(this); dialog.setObjectName("examplesDialog"); dialog.setWindowTitle("Примеры оптических систем");
    auto* form = new QVBoxLayout(&dialog);
    auto* info = new QLabel("Выберите готовую систему. Изменения сохраняйте отдельным проектом через «Сохранить как».");
    info->setWordWrap(true); form->addWidget(info);
    auto* binocular = new QPushButton("Бинокулярная система Порро…");
    binocular->setObjectName("porroBinocularExampleButton");
    form->addWidget(binocular);
    connect(binocular, &QPushButton::clicked, &dialog, [&] {
        QDialog options(&dialog);
        options.setWindowTitle("Двухканальный бинокуляр Порро");
        auto* settings = new QFormLayout(&options);
        auto* spacing = spin(64, 45, 80, 1);
        auto* power = spin(8, 2, 12, 1);
        settings->addRow("Межзрачковое расстояние, мм", spacing);
        settings->addRow("Угловое увеличение", power);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText("Создать");
        buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
        settings->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &options, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &options, &QDialog::reject);
        if (options.exec() != QDialog::Accepted || !mayDiscard()) return;
        try {
            auto binocularProject = porroBinocularProject(spacing->value(), power->value());
            validateProject(binocularProject);
            setProject(std::move(binocularProject));
            path_.clear();
            dialog.accept();
        } catch (const std::exception& e) {
            error(e);
        }
    });
    auto* eye = new QPushButton("Глаз Гульстранда № 1 (6 преломляющих поверхностей)");
    eye->setObjectName("gullstrandExampleButton"); form->addWidget(eye);
    connect(eye,&QPushButton::clicked,&dialog,[&]{
        if(!mayDiscard())return;setProject(gullstrandEyeProject());path_.clear();dialog.accept();
    });
    auto* list = new QListWidget; list->setObjectName("exampleList"); form->addWidget(list);
    const QDir app(QCoreApplication::applicationDirPath());
    for(const auto& candidate : {app.filePath("../examples"),app.filePath("../../../examples"),QString(OPTICS_EXAMPLES_DIR)}) {
        const QDir directory(candidate); if(!directory.exists())continue;
        for(const auto& name : directory.entryList({"*.optcad"},QDir::Files)) {
            auto* item=new QListWidgetItem(name,list); item->setData(Qt::UserRole,directory.absoluteFilePath(name));
        }
        if(list->count())break;
    }
    auto* load = new QPushButton("Открыть выбранный пример"); load->setObjectName("openSelectedExample"); form->addWidget(load);
    auto openSelected=[&]{
        if(!list->currentItem() || !mayDiscard())return;
        try {setProject(loadProject(list->currentItem()->data(Qt::UserRole).toString()));path_.clear();dialog.accept();}
        catch(const std::exception& e){error(e);}
    };
    connect(load,&QPushButton::clicked,&dialog,openSelected);
    connect(list,&QListWidget::itemDoubleClicked,&dialog,openSelected);
    if(list->count())list->setCurrentRow(0); dialog.resize(660,430); dialog.exec();
}

void Window::closeEvent(QCloseEvent* e) {
    if (mayDiscard()) {
        cancel_->store(true);
        e->accept();
    } else
        e->ignore();
}
void Window::writeExamples(const QString& directory) {
    QDir().mkpath(directory);
    saveProject(QDir(directory).filePath("conjugates_tolerances.optcad"),conjugatesProject());
    saveProject(QDir(directory).filePath("xy_freeform.optcad"),freeformProject());
    Project p;
    optics::autofocus(p.system, p.catalog);
    saveProject(directory + "/singlet.optcad", p);
    p.mode = 1;
    saveProject(directory + "/led_illuminator.optcad", p);
    p.mode = 0;
    p.system.name = "Ахроматический дублет";
    p.system.pupilDiameter = 8;
    p.system.fields = {{0, 0, 1}, {0, 2, 1}};
    Surface a, b, c;
    a.name = "Крон · передняя";
    a.radius = 45;
    a.thickness = 5;
    a.material = "N-BK7";
    b.name = "Склейка крон/флинт";
    b.radius = -35;
    b.thickness = 2;
    b.material = "N-F2";
    c.name = "Флинт · задняя";
    c.radius = -110;
    c.thickness = 60;
    p.system.surfaces = {a, b, c};
    optics::autofocus(p.system, p.catalog);
    saveProject(directory + "/achromat.optcad", p);
    p.mode = 1;
    p.scene = Scene::prismDemo(p.catalog);
    saveProject(directory + "/spectral_prism.optcad", p);
    Project linked;
    linked.system.name = "Линза — связанный радиус и толщина края";
    ParameterSolve pickup;
    pickup.surface = 1; pickup.reference = 0; pickup.scale = -1;
    ParameterSolve edge;
    edge.parameter = SolveParameter::Thickness; edge.kind = SolveKind::EdgeThickness;
    edge.surface = 0; edge.reference = 1; edge.height = 12.5; edge.value = 1;
    linked.system.solves = {pickup, edge};
    applySolves(linked.system, linked.catalog);
    optics::autofocus(linked.system, linked.catalog);
    saveProject(directory + "/linked_singlet.optcad", linked);
    Project marginal;
    marginal.system.name = "Линза — фокус по краевому лучу";
    ParameterSolve ray;
    ray.parameter = SolveParameter::Thickness; ray.kind = SolveKind::MarginalHeight;
    ray.surface = 1; ray.reference = 2; ray.value = 0; ray.pupil = 1;
    marginal.system.solves = {ray};
    applySolves(marginal.system, marginal.catalog);
    saveProject(directory + "/marginal_focus.optcad", marginal);
    Project vignetted;
    vignetted.system.name = "Линза — виньетирование полей";
    vignetted.system.fields[1].vuy = .2; vignetted.system.fields[1].vly = .25;
    vignetted.system.fields[2].vuy = .4; vignetted.system.fields[2].vly = .4;
    optics::autofocus(vignetted.system, vignetted.catalog);
    saveProject(directory + "/vignetted_singlet.optcad", vignetted);
    Project finite;
    finite.system.name = "Линза — конечный объект по высоте";
    finite.system.fieldType = FieldType::ObjectHeight; finite.system.objectDistance = 200;
    finite.system.fields = {{0, 0, 1}, {0, -5, 1}, {0, -10, 1}};
    optics::autofocus(finite.system, finite.catalog);
    saveProject(directory + "/object_height.optcad", finite);
    Project image;
    image.system.name = "Линза — параксиальная высота изображения";
    image.system.fieldType = FieldType::ParaxialImageHeight;
    image.system.fields = {{0, 0, 1}, {0, 3, 1}, {0, 5, 1}};
    optics::autofocus(image.system, image.catalog);
    saveProject(directory + "/image_height.optcad", image);
    image.system.name = "Линза — реальная высота изображения";
    image.system.fieldType = FieldType::RealImageHeight;
    saveProject(directory + "/real_image_height.optcad", image);
    Project aspheric;
    aspheric.system.name = "Линза — чётная и нечётная асферика";
    aspheric.system.surfaces[0].asphere[4] = 1e-17;
    aspheric.system.surfaces[1].oddAsphere[0] = 1e-7;
    aspheric.system.pupilDiameter = 2;
    aspheric.workspace["advancedSurfaceColumns"] = true;
    aspheric.workspace["polychromaticDiffraction"] = true;
    optics::autofocus(aspheric.system, aspheric.catalog);
    saveProject(directory + "/aspheric_singlet.optcad", aspheric);
    saveProject(directory + "/gullstrand_eye.optcad", gullstrandEyeProject());
    auto dls=Project{}; dls.system.name="DLS — фокусировка и форма линзы";
    optics::autofocus(dls.system,dls.catalog);dls.system.surfaces.back().thickness+=4;
    auto plan=defaultOptimization(dls.system,dls.catalog);
    plan.algorithm=OptimizationAlgorithm::LevenbergMarquardt;plan.starts=3;
    plan.variables.push_back({VariableParameter::Thickness,dls.system.surfaces.size()-1,35,65,1});
    std::erase_if(plan.variables,[](const auto& v){return v.parameter==VariableParameter::Defocus;});
    dls.optimization=plan;
    saveProject(directory+"/dls_focus.optcad",dls);
    saveProject(directory+"/folded_mirror.optcad",foldedMirrorProject());
    saveProject(directory+"/coordinate_group.optcad",coordinateGroupProject());
    saveProject(directory+"/afocal_telescope.optcad",afocalTelescopeProject());
    saveProject(directory+"/cylindrical_lens.optcad",cylindricalLensProject());
    saveProject(directory+"/toroidal_lens.optcad",toroidalLensProject());
    saveProject(directory+"/obscured_aperture.optcad",obscuredApertureProject());
}
static void reportDialog(QWidget* parent, QString title, QString text) {
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.resize(900, 580);
    auto* layout = new QVBoxLayout(&dialog);
    auto* edit = new QPlainTextEdit(text);
    edit->setReadOnly(true);
    const auto fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    edit->setStyleSheet(QString("font-family: '%1'").arg(fixed.family()));
    edit->setFont(fixed);
    edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    edit->setTabStopDistance(QFontMetricsF(fixed).horizontalAdvance(' ') * 20);
    layout->addWidget(edit);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Close);
    buttons->button(QDialogButtonBox::Save)->setText("Сохранить");
    buttons->button(QDialogButtonBox::Close)->setText("Закрыть");
    layout->addWidget(buttons);
    QObject::connect(buttons->button(QDialogButtonBox::Close), &QPushButton::clicked, &dialog,
                     &QDialog::accept);
    QObject::connect(buttons->button(QDialogButtonBox::Save), &QPushButton::clicked, &dialog, [&] {
        auto path =
            QFileDialog::getSaveFileName(&dialog, "Сохранить числовой отчёт", {}, "Текст (*.txt)");
        if (path.isEmpty())
            return;
        QSaveFile f(path);
        auto bytes = text.toUtf8();
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit())
            QMessageBox::warning(&dialog, "Отчёт не сохранён", path + ": " + f.errorString());
    });
    dialog.exec();
}
void Window::rayReport() {
    QDialog dialog(this);
    dialog.setWindowTitle("Трассировка одиночного луча");
    auto* form = new QFormLayout(&dialog);
    auto* px = spin(0, -1, 1);
    auto* py = spin(.5, -1, 1);
    auto* field = new QComboBox;
    for (auto f : project_.system.fields)
        field->addItem(QString("%1 %3 / %2 %3").arg(f.x).arg(f.y).arg(QString::fromUtf8(fieldUnit(project_.system.fieldType))));
    auto* wave = new QComboBox;
    for (auto w : project_.system.wavelengths)
        wave->addItem(num(w.um) + " мкм");
    wave->setCurrentIndex(project_.system.primary);
    form->addRow("X в зрачке", px);
    form->addRow("Y в зрачке", py);
    form->addRow("Поле", field);
    form->addRow("Длина волны", wave);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Применить");
    buttons->button(QDialogButtonBox::Cancel)->setText("Отмена");
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    if (dialog.exec() != QDialog::Accepted)
        return;
    try {
        auto& s = project_.system;
        auto errs = s.validate(project_.catalog);
        if (!errs.empty())
            throw std::invalid_argument(errs.front());
        auto t =
            trace(s, project_.catalog,
                  pupilRay(s, project_.catalog, s.fields.at(field->currentIndex()),
                           s.wavelengths.at(wave->currentIndex()).um, px->value(), py->value()),
                  !s.afocalImageSpace);
        QString text = "ТОЧКИ ТРАЕКТОРИИ В ММ\n\nУзел\tX\tY\tZ\n";
        for (size_t i = 0; i < t.points.size(); ++i) {
            auto v = t.points[i]-globalCoordinateOrigin(project_);
            text += QString("%1\t%2\t%3\t%4\n")
                        .arg(i)
                        .arg(v.x, 0, 'g', 12)
                        .arg(v.y, 0, 'g', 12)
                        .arg(v.z, 0, 'g', 12);
        }
        const QStringList statuses = {"Луч достиг изображения", "Нет пересечения",
                                      "Отсечён апертурой", "Полное внутреннее отражение",
                                      "Некорректные данные"};
        text += QString("\nСтатус: %1\nOPL до последней физической поверхности: %2 "
                        "мм\nОтносительная мощность: %3\nВыходное направление: %4, %5, %6\n")
                    .arg(t.backwardImageProjection ? QString("Построена обратная проекция к виртуальной плоскости")
                        : s.afocalImageSpace && t.status == TraceStatus::Complete ? QString("Луч прошёл выходную поверхность")
                        : statuses[int(t.status)])
                    .arg(t.opl, 0, 'g', 12)
                    .arg(t.power, 0, 'g', 12)
                    .arg(t.exitDirection.x, 0, 'g', 12)
                    .arg(t.exitDirection.y, 0, 'g', 12)
                    .arg(t.exitDirection.z, 0, 'g', 12);
        if (t.exitPolarization) {
            const auto& [axis, stokes] = *t.exitPolarization;
            text += QString("Выходные Q/I, U/I, V/I: %1, %2, %3\nОсь отсчёта: %4, %5, %6\n")
                .arg(num(stokes.x), num(stokes.y), num(stokes.z), num(axis.x), num(axis.y), num(axis.z));
        }
        if (t.bulkAbsorbedPower > 0)
            text += "Поглощено внутри материалов: " + num(t.bulkAbsorbedPower) + "\n";
        if(s.formalGeometry)text.prepend("ФОРМАЛЬНОЕ РЕШЕНИЕ — физически недостоверная геометрия\n");
        reportDialog(this, "Одиночный луч", text);
    } catch (const std::exception& e) {
        error(e);
    }
}
void Window::paraxialReport() {
    try {
        auto& s = project_.system;
        auto data = paraxial(s, project_.catalog, s.wavelengths[s.primary].um);
        QString text =
            QString("ПАРАКСИАЛЬНЫЙ РАСЧЁТ\nЦентрированные преломляющие поверхности · вектор (y, "
                    "n·u)\n\nEFL = %1 мм\nBFL = %2 мм\nf/# = %3\n\nABCD\n%4\t%5\n%6\t%7\n\n")
                .arg(data.efl, 0, 'g', 12)
                .arg(data.bfl, 0, 'g', 12)
                .arg(data.fNumber, 0, 'g', 12)
                .arg(data.matrix[0], 0, 'g', 12)
                .arg(data.matrix[1], 0, 'g', 12)
                .arg(data.matrix[2], 0, 'g', 12)
                .arg(data.matrix[3], 0, 'g', 12);
        text += "Поверхность\tВысота y, мм\tУгол u, рад\tИндекс n\n";
        double h = s.pupilDiameter / 2, u = 0, n = 1;
        for (size_t i = 0; i < s.surfaces.size(); ++i) {
            auto a = s.surfaces[i];
            double next = a.kind == SurfaceKind::Stop
                              ? n
                              : project_.catalog.get(a.material).index(s.wavelengths[s.primary].um);
            if (a.radius != 0)
                u -= (next - n) / a.radius * h;
            n = next;
            text += QString("%1\t%2\t%3\t%4\n")
                        .arg(i + 1)
                        .arg(h, 0, 'g', 12)
                        .arg(u / n, 0, 'g', 12)
                        .arg(n, 0, 'g', 12);
            h += a.thickness * u / n;
        }
        reportDialog(this, "Параксиальная трассировка", text);
    } catch (const std::exception& e) {
        error(e);
    }
}
void Window::prescription() {
    auto& s = project_.system;
    QString text =
        "ОПИСАНИЕ СИСТЕМЫ\n" + str(s.name) +
        "\nЕдиницы: мм, мкм, градусы\n\n№\tРадиус\tТолщина\tМатериал\tПолудиаметр\tКоника\n";
    for (size_t i = 0; i < s.surfaces.size(); ++i) {
        auto a = s.surfaces[i];
        text += QString("%1%2\t%3\t%4\t%5\t%6\t%7\n")
                    .arg(i + 1)
                    .arg(i == s.stop ? " STOP" : "")
                    .arg(a.radius, 0, 'g', 12)
                    .arg(a.thickness, 0, 'g', 12)
                    .arg(str(a.material))
                    .arg(a.semiDiameter, 0, 'g', 12)
                    .arg(a.conic, 0, 'g', 12);
    }
    try {
        const auto p = paraxial(s, project_.catalog, s.wavelengths.at(s.primary).um);
        text += QString("\nEFL %1 мм    BFL %2 мм    f/%3    рабочее f/%4\n")
            .arg(num(p.efl), num(p.bfl), num(p.fNumber), p.workingFNumber > 0 ? num(p.workingFNumber) : "—");
    } catch (const std::exception& e) {
        text += "\nПервый порядок: " + QString::fromUtf8(e.what()) + "\n";
    }
    text += "\nВолны, мкм (вес):\n";
    for (auto w : s.wavelengths)
        text += num(w.um) + " (" + num(w.weight) + ")\n";
    text += "\nПоля X/Y, " + QString::fromUtf8(fieldUnit(s.fieldType)) + " (вес); тип " + QString::number(int(s.fieldType)) + ":\n";
    for (auto f : s.fields)
        text += num(f.x) + ", " + num(f.y) + " (" + num(f.weight) + ")\n";
    reportDialog(this, "Описание системы", text);
}

bool Window::eventFilter(QObject* object,QEvent* event) {
    if(object==surfaces_ && event->type()==QEvent::KeyPress && !project_.mode){
        auto* key=static_cast<QKeyEvent*>(event);
        if(key->matches(QKeySequence::Copy)){copySurfaces();return true;}
        if(key->matches(QKeySequence::Paste)){pasteSurfaces();return true;}
        if(key->key()==Qt::Key_Delete || key->key()==Qt::Key_Backspace){removeSurfaces();return true;}
        if(key->modifiers() & Qt::ControlModifier){
            if(key->key()==Qt::Key_Up){moveSurface(-1);return true;}
            if(key->key()==Qt::Key_Down){moveSurface(1);return true;}
        }
    }
    return QMainWindow::eventFilter(object,event);
}
void Window::copySurfaces() {
    if(project_.mode)return;
    QSet<int> indices;for(auto* item:surfaces_->selectedItems())if(item->row()>0 && item->row()<=int(project_.system.surfaces.size()))indices.insert(item->row()-1);
    if(indices.empty() && surfaces_->currentRow()>0 && surfaces_->currentRow()<=int(project_.system.surfaces.size()))indices.insert(surfaces_->currentRow()-1);
    auto sorted=indices.values();std::sort(sorted.begin(),sorted.end());if(sorted.empty())return;
    QJsonArray rows;for(int i:sorted)rows.append(i);
    auto* mime=new QMimeData;
    mime->setData("application/x-opticalcad-surfaces",QJsonDocument(QJsonObject{{"project",QJsonDocument::fromJson(serializeProject(project_)).object()},{"rows",rows}}).toJson());
    mime->setText(QString("Optical CAD: %1 поверхностей").arg(rows.size()));QApplication::clipboard()->setMimeData(mime);
    status_->setText(QString("Скопировано строк: %1").arg(rows.size()));
}
void Window::pasteSurfaces() {
    if(project_.mode)return;
    try {
        const auto* mime=QApplication::clipboard()->mimeData();if(!mime->hasFormat("application/x-opticalcad-surfaces"))return;
        const auto data=QJsonDocument::fromJson(mime->data("application/x-opticalcad-surfaces")).object();
        auto source=deserializeProject(QJsonDocument(data["project"].toObject()).toJson(),false);
        const auto rows=data["rows"].toArray();if(rows.empty() || project_.system.surfaces.size()+rows.size()>500)throw std::invalid_argument("Можно вставить не более 500 поверхностей");
        const bool sameSequence=data["project"].toObject()["sequential"]==QJsonDocument::fromJson(serializeProject(project_)).object()["sequential"];
        auto candidate=project_;const size_t count=candidate.system.surfaces.size();const size_t at=std::clamp(selected_+1,0,int(count));
        const auto srcMaterials=data["project"].toObject()["materials"].toArray();
        const auto dstMaterials=QJsonDocument::fromJson(serializeProject(candidate)).object()["materials"].toArray();
        for(size_t m=0;m<source.catalog.materials.size();++m){const auto& material=source.catalog.materials[m];
            auto found=std::find_if(candidate.catalog.materials.begin(),candidate.catalog.materials.end(),[&](const auto& a){return a.name==material.name;});
            if(found==candidate.catalog.materials.end())candidate.catalog.materials.push_back(material);
            else {const auto dst=std::find_if(dstMaterials.begin(),dstMaterials.end(),[&](const auto& a){return a.toObject()["name"].toString().toStdString()==material.name;});
                const auto src=std::find_if(srcMaterials.begin(),srcMaterials.end(),[&](const auto& a){return a.toObject()["name"].toString().toStdString()==material.name;});
                if(src!=srcMaterials.end() && dst!=dstMaterials.end() && *src!=*dst)throw std::invalid_argument("Каталоги содержат разные материалы с одним именем; согласуйте каталог перед вставкой");}
        }
        std::vector<size_t> oldMap(count+1);for(size_t i=0;i<=count;++i)oldMap[i]=i<at?i:i+rows.size();
        reindexStudies(candidate,oldMap);
        std::vector<size_t> copiedMap(source.system.surfaces.size()+1,SIZE_MAX);
        std::vector<Surface> added;
        for(const auto& value:rows){const int i=value.toInt(-1);if(i<0 || i>=int(source.system.surfaces.size()) || copiedMap[i]!=SIZE_MAX)throw std::invalid_argument("Некорректный диапазон буфера обмена");copiedMap[i]=at+added.size();added.push_back(source.system.surfaces[i]);}
        if(rows.last().toInt()==int(source.system.surfaces.size()-1))copiedMap.back()=at+added.size();
        auto remap=[&](size_t i){if(i<copiedMap.size() && copiedMap[i]!=SIZE_MAX)return copiedMap[i];
            if(sameSequence && i<oldMap.size())return oldMap[i];
            throw std::invalid_argument("Скопируйте также поверхности, на которые ссылаются связи или координаты");};
        candidate.system.stop=oldMap[candidate.system.stop];
        auto transformed=candidate.system;transformed.surfaces.insert(transformed.surfaces.begin()+at,added.size(),Surface{});
        reindexSolves(transformed,oldMap,candidate.catalog);candidate.system=std::move(transformed);
        candidate.system.surfaces.erase(candidate.system.surfaces.begin()+at,candidate.system.surfaces.begin()+at+added.size());
        for(auto& face:added)if(face.coordinates.reference>=0)face.coordinates.reference=int(remap(size_t(face.coordinates.reference)));
        candidate.system.surfaces.insert(candidate.system.surfaces.begin()+at,added.begin(),added.end());

        for(auto rule:source.system.solves)if(copiedMap[rule.surface]!=SIZE_MAX){rule.surface=remap(rule.surface);
            if(rule.kind==SolveKind::Pickup || rule.kind==SolveKind::CurvaturePickup || rule.kind==SolveKind::EdgeThickness || rule.kind==SolveKind::MarginalHeight)rule.reference=remap(rule.reference);
            if(rule.kind==SolveKind::OverallLength){rule.first=remap(rule.first);rule.last=remap(rule.last);}
            candidate.system.solves.push_back(rule);}
        reindexOptimization(candidate,at,0,added.size());
        applySolves(candidate.system,candidate.catalog);checkpoint();project_=std::move(candidate);selected_=int(at);changed();
    } catch(const std::exception& e){error(e);}
}
void Window::removeSurfaces() {
    if(project_.mode)return;
    QSet<int> rows;for(auto* item:surfaces_->selectedItems())if(item->row()>0 && item->row()<=int(project_.system.surfaces.size()))rows.insert(item->row()-1);
    if(rows.empty() && surfaces_->currentRow()>0 && surfaces_->currentRow()<=int(project_.system.surfaces.size()))rows.insert(surfaces_->currentRow()-1);
    if(rows.empty() || rows.size()>=int(project_.system.surfaces.size()))return;
    try {
        auto candidate=project_;const size_t n=candidate.system.surfaces.size();std::vector<size_t> map(n+1);size_t out=0;
        for(size_t i=0;i<n;++i)map[i]=rows.contains(int(i))?SIZE_MAX:out++;map[n]=out;
        auto sorted=rows.values();std::sort(sorted.begin(),sorted.end(),std::greater<int>());
        for(int i:sorted){candidate.system.surfaces.erase(candidate.system.surfaces.begin()+i);reindexOptimization(candidate,size_t(i),1,0);}
        const size_t stop=candidate.system.stop;candidate.system.stop=map[stop]==SIZE_MAX?0:map[stop];
        reindexStudies(candidate,map);reindexSolves(candidate.system,map,candidate.catalog);checkpoint();project_=std::move(candidate);selected_=0;changed();
    }catch(const std::exception& e){error(e);}
}
void Window::autoApertures() {
    if(project_.mode)return;
    try {
        auto candidate=project_;auto sample=resolvedSystem(candidate.system,candidate.catalog);
        if(sample.surfaces.empty() || sample.stop>=sample.surfaces.size())return;
        const auto original=sample;
        for(size_t i=0;i<sample.surfaces.size();++i)if(i!=sample.stop){sample.surfaces[i].clipSemiDiameter=false;sample.surfaces[i].clearRadius=0;sample.surfaces[i].aperture={};sample.surfaces[i].obscurationInner=sample.surfaces[i].obscurationOuter=0;}
        sample.formalGeometry=true;sample.imageSemiDiameter=0;
        std::vector<double> radius(sample.surfaces.size());size_t passed=0;
        const int grid=std::max(17,sample.pupilGrid);
        const auto frames=sequentialFrames(sample,candidate.catalog);
        for(const auto& field:sample.fields)for(const auto wave:sample.wavelengths)for(int y=0;y<grid;++y)for(int x=0;x<grid;++x){
            const double px=2.*x/(grid-1)-1,py=2.*y/(grid-1)-1;if(px*px+py*py>1+1e-12)continue;
            const auto path=trace(sample,candidate.catalog,pupilRay(sample,candidate.catalog,field,wave.um,px,py),false);
            bool stopPassed=false;
            for(size_t j=0;j<path.surfaceIndices.size();++j)if(path.surfaceIndices[j]==sample.stop && !(path.status==TraceStatus::Vignetted && path.failedSurface==sample.stop))stopPassed=true;
            if(!stopPassed)continue;++passed;
            for(size_t j=0;j<path.surfaceIndices.size();++j){const auto i=path.surfaceIndices[j];const auto point=frames.surfaces[i].local(path.points[j+1]);radius[i]=std::max(radius[i],std::hypot(point.x,point.y));}
        }
        if(!passed)throw std::invalid_argument("Нет лучей, прошедших STOP; полудиаметры не изменены");
        for(size_t i=0;i<radius.size();++i)if(i!=sample.stop && radius[i]>0 && candidate.system.surfaces[i].enabled && original.surfaces[i].clearRadius==0 && original.surfaces[i].aperture.shape==ApertureShape::Circle && original.surfaces[i].aperture.obscuration==0)candidate.system.surfaces[i].semiDiameter=radius[i]*1.01;
        const auto invalid=candidate.system.validate(candidate.catalog);if(!invalid.empty())throw std::invalid_argument(invalid.front());
        checkpoint();project_=std::move(candidate);changed();status_->setText(QString("Полудиаметры по STOP: сетка %1×%1, %2 лучей, запас 1%; явные маски сохранены").arg(grid).arg(passed));
    }catch(const std::exception& e){error(e);}
}
