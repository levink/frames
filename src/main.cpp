#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <chrono>
#include <functional>
#include "io/io.h"
#include "util/filedialog.h"
#include "util/fs.h"
#include "video/video.h"
#include "render.h"
#include "resources.h"
#include "workstate.h"
#include "imgui.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"

using namespace video;
using std::cout;
using std::endl;
using std::list;
using std::function;
using std::string;
using std::chrono::steady_clock;

namespace cmd {
    static void openFile();
    static void openFolder();
    static void quitProgram();
}

namespace ui {

    namespace dragDrop {
        constexpr static const char* PATH_TAG = "DRAG_DROP_PATH";
        static const void* packPath(const fs::path* pointer) {
            return pointer;
        }
        static const fs::path* unpackPath(void* data) {
            return *(fs::path**)(data);   // Take care =)
        }
    }

    enum SplitMode {
        Single = 0,
        HSplit = 1,
        VSplit = 2
    };

    enum WorkMode {
        MoveVideo = 0,
        DrawLines = 1
    };

    class WorkModeHelper {
        bool alt = false;
        WorkMode modeActive = WorkMode::MoveVideo;
        WorkMode modeResult = WorkMode::MoveVideo;
        static WorkMode update(WorkMode mode, bool alt) {
            if (alt) {
                return static_cast<WorkMode>((mode + 1) % 2);
            }
            return mode;
        }
    public:
        void holdAlt(bool pressed) {
            alt = pressed;
            modeResult = update(modeActive, alt);
        }
        void set(WorkMode value) {
            modeActive = value;
            modeResult = update(modeActive, alt);
            cout << "set work mode " << modeActive << " alt=" << alt << endl;
        }
        const WorkMode& get() const {
            return modeResult;
        }
    };

    struct MainWindow {
    private:
        GLFWwindow* win = nullptr;
        int width = 1000;
        int height = 800;
    public:
        GLFWwindow* create() {
            win = glfwCreateWindow(width, height, resources::programName, nullptr, nullptr);
            return win;
        }
        void reshape(int w, int h) {
            if (!w || !h) {
                return;
            }

            width = w;
            height = h;
        }
        void setSize(int w, int h) {
            if (win) {
                glfwSetWindowSize(win, w, h);
            }
        }
        void close() const {
            if (win) {
                glfwSetWindowShouldClose(win, GL_TRUE);
            }
        }
        void saveState(WorkState& ws) const {
            auto& state = ws.main;
            state.width = width;
            state.height = height;
        }
        void restoreState(const WorkState& ws) {
            auto& state = ws.main;
            width = state.width;
            height = state.height;
        }
    };

    struct Slider {
        float progress = 0;
        char seconds[6] = {0};  // mm:ss 
        bool hold = false;
    private:
        float lastProgress = 0;
        time_point lastUpdate;
    public:
        bool update(bool active) {
            using std::chrono::milliseconds;

            if (!hold && active) {
                hold = true;
                updateValue(steady_clock::now());
                return true;
            }
            if (hold && !active) {
                hold = false;
                updateValue(steady_clock::now());
                return true;
            }
            if (hold) {
                auto now = steady_clock::now();
                auto delta = duration_cast<milliseconds>(now - lastUpdate).count();
                if (delta > 250) {
                    return updateValue(now);
                }
            }
            return false;
        }
    private:
        bool updateValue(const steady_clock::time_point& time) {
            if (lastProgress != progress) {
                lastProgress = progress;
                lastUpdate = time;
                return true;
            }
            return false;
        }
    };

    struct FrameWindow {
        char id[20];
        char name[128];
        bool frameHovered;
        bool slideHovered;
        bool hasVideo;
        ImTextureID textureId;
        ImVec2 size;
        Slider slider;
        function<void(bool)> hoverFrameFn;
        function<void(bool)> hoverSlideFn;
        function<void(int, int)> mouseFn;
        function<void(float, bool)> slideFn;
        function<void(const ImVec2&)> reshapeFn;
        function<void(const string&)> acceptDropFn;
        function<void(void)> closeFn;

        explicit FrameWindow(const char* label, const char* id) :
            id({ 0 }),
            frameHovered(false),
            slideHovered(false),
            hasVideo(false),
            textureId(ImTextureID_Invalid) {
            strncpy(this->id, id, sizeof(this->id));
            setName(label);
        }
        void setName(const char* label) {
            
            /*
                The 'name' buffer should contains "{label}{id}" where
                    {id} is ANSI string
                    {label} is UTF8 string

                We are control id, but not a label and its size. 
                So we should trim the label if it is too long. 
                And copy to the 'name' buffer only trimmed part of the label.
               
                Todo:
                    calc trim size for label more accurate cause it is utf8 string
            */
            
            if (label == nullptr) {                
                const size_t idSize = strlen(id);
                memset(name, 0, sizeof(name));
                snprintf(name, idSize + 1, "%s", id);
            }
            else {
                constexpr size_t bufSize = sizeof(name) - 1; //reserve last byte for '\0'
                const size_t idSize = strlen(id);
                const size_t available = bufSize >= idSize ? bufSize - idSize : 0;
                const size_t labelSize = strlen(label);
                const size_t trimSize = std::min(available, labelSize);

                memset(name, 0, sizeof(name));
                snprintf(name, trimSize + 1, "%s", label);
                snprintf(name + trimSize, idSize + 1, "%s", id);
            }
        }
        void setVideo(bool value) {
            hasVideo = value;
        }
        void setProgress(float progress, int64_t seconds) {
            slider.progress = progress;
            
            int mm = (seconds % 3600) / 60;
            int ss = (seconds % 60);
            snprintf(slider.seconds, sizeof(slider.seconds), "%02d:%02d", mm, ss);
        }
        void setTextureID(const ImTextureID& value) {
            textureId = value;
        }
        void draw() {
            bool openedPrevFrame = hasVideo;

            ImGui::SetNextWindowBgAlpha(0.1f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));

            auto flags = 
                ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoMove;
            if (!hasVideo) {
                flags |= ImGuiWindowFlags_NoTitleBar;
            }
            ImGui::Begin(name, &hasVideo, flags);

            auto cursor = ImGui::GetCursorScreenPos();
            auto region = ImGui::GetContentRegionAvail();
            bool changed = updateSize(region);
            if (changed && reshapeFn) {
                reshapeFn(region);
            }

            // render texture contains video and/or lines && points
            ImGui::Image(textureId, ImVec2(region.x, region.y), ImVec2(0, 1), ImVec2(1, 0));
            
            // invisible button
            {
                ImGui::SetCursorScreenPos(ImVec2(cursor.x, cursor.y));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4)); 
                ImGui::BeginChild("invisible_btn_parent", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
                ImGui::InvisibleButton("invisible_btn", ImGui::GetContentRegionAvail(), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
                
                bool hovered = ImGui::IsItemHovered();
                if (hoverFrameFn && frameHovered != hovered) {
                    frameHovered = hovered;
                    hoverFrameFn(hovered);
                }

                if (mouseFn && frameHovered) {
                    ImGuiIO& io = ImGui::GetIO();
                    auto localX = io.MousePos.x - cursor.x;
                    auto localY = io.MousePos.y - cursor.y;
                    mouseFn(localX, localY);
                }
                if (acceptDropFn && ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(dragDrop::PATH_TAG)) {
                        auto path = dragDrop::unpackPath(payload->Data);
                        auto str = toUTF8(*path);
                        acceptDropFn(str);
                    }
                    ImGui::EndDragDropTarget();
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
            }

            // slider
            if (hasVideo) {
                constexpr int padding = 8;
                auto cursor = ImGui::GetCursorScreenPos();
                cursor.y -= ImGui::GetFrameHeightWithSpacing() + padding * 2 + 4;
                ImGui::SetCursorScreenPos(cursor);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
                ImGui::BeginChild("slider", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
                ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x);
                ImGui::SliderFloat("##slider", &slider.progress, 0.0f, 100.0f, slider.seconds, ImGuiSliderFlags_AlwaysClamp);
                bool changedByUser = slider.update(ImGui::IsItemActive());
                if (changedByUser && slideFn) {
                    slideFn(slider.progress, slider.hold);
                }
                ImGui::PopItemWidth();
                ImGui::EndChild();

                bool hovered = ImGui::IsItemHovered();                
                if (hoverSlideFn && slideHovered != hovered) {
                    slideHovered = hovered;
                    hoverSlideFn(hovered);
                }

                ImGui::PopStyleVar();
            }

            ImGui::End();
            ImGui::PopStyleVar();

            if (!hasVideo && openedPrevFrame && closeFn) {
                closeFn();
            }
        }
        bool updateSize(const ImVec2& newSize) {
            bool changed =
                size.x != newSize.x ||
                size.y != newSize.y;
            size = newSize;
            return changed;
        }
        bool hovered() const {
            return frameHovered || slideHovered;
        }
    };

    struct FileTreeWindow {
    private:

        struct FileItem {
            fs::path path;
            string name;
        };

        struct TreeNode {
            bool folder = false;
            bool loaded = false;
            bool closed = false;
            bool expanded = false;
            bool topLevel = false;
            fs::path path;
            string name;
            list<TreeNode> childreen;
        };

        char searchBuffer[32] = { 0 };
        list<FileItem> files;
        list<TreeNode> folders;

    public:
        void openFolder(const string& pathUTF8) {
            fs::path path = fs::u8path(pathUTF8);

            if (!fs::exists(path)) {
                return;
            }

            TreeNode& item = folders.emplace_back();

            if (fs::is_directory(path)) {
                item.folder = true;
                item.loaded = true;
                item.closed = false;
                item.expanded = true;
                item.topLevel = true;
                item.path = path;
                item.name = toUTF8(path.filename());
                loadChildreen(item);
            }
            else {
                std::cout << "runtime error" << std::endl;
                throw new std::runtime_error("runtime error. todo this");
                /*folder.folder = false;
                folder.loaded = false;
                folder.expanded = false;
                folder.path = path;
                folder.name = toUTF8(path.filename());*/
            }
        }
        void closeFolder(int index) {
            auto it = folders.begin();
            std::advance(it, index);
            folders.erase(it);
        }
        void openFile(const string& pathUTF8) {
            fs::path path = fs::u8path(pathUTF8);
            bool exists = fs::exists(path);
            if (!exists) {
                return;
            }

            string name = toUTF8(path.filename());
            files.emplace_front(FileItem{
                std::move(path),
                std::move(name)
            });
        }
        void saveState(WorkState& ws) const {
            auto& state = ws.fileTree;
            
            state.files.reserve(files.size());
            for (auto& item : files) {
                state.files.push_back(toUTF8(item.path));
            }

            state.folders.reserve(folders.size());
            for (auto& item : folders) {
                state.folders.push_back(toUTF8(item.path));
            }
        }
        void restoreState(const WorkState& ws) {

            auto& files = ws.fileTree.files;
            for (auto it = files.rbegin(); it != files.rend(); it++) {
                openFile(*it);
            }
            
            auto& folders = ws.fileTree.folders;
            for (auto it = folders.rbegin(); it != folders.rend(); it++) {
                openFolder(*it);
            }
        }
        void draw() {
            int item_id = 0;
            const auto regionX = ImGui::GetContentRegionAvail().x;
            const auto btnSize = ImVec2(regionX, 0);
            ImGui::SetNextItemWidth(regionX);
            ImGui::InputTextWithHint("##filter", "Search...", searchBuffer, 32);
            ImGui::Spacing();

            const bool hasFiles = !files.empty();
            const bool hasFolders = !folders.empty();
            if (hasFiles) {

                FileItem* itemForDelete = nullptr;
                ImGuiStyle& style = ImGui::GetStyle();
                auto group_start = ImGui::GetCursorPosX() + style.FramePadding.x;
                auto group_size = ImVec2(regionX - 2 * style.FramePadding.x, 0);
                auto btn_offset = group_size.x - style.ItemSpacing.x - style.FramePadding.x;
               
                ImGui::SetCursorPosX(group_start);
                ImGui::BeginGroup();
                for (auto& item : files) {
                    ImGui::PushID(item_id++);
                    ImGui::SetNextItemAllowOverlap();
                    ImGui::Selectable(item.name.c_str(), false, 0, group_size);
                    setDragDrop(&item.path, item.name);

                    ImGui::SameLine(btn_offset);
                    if (ImGui::SmallButton("X")) {
                        itemForDelete = &item;
                    }
                    ImGui::SetItemTooltip("Close");
                    ImGui::PopID();
                }
                ImGui::EndGroup();

                if (itemForDelete) {
                    files.remove_if([itemForDelete](FileItem& node) {
                        return itemForDelete == &node;
                    });
                }
            }

            if (hasFiles && hasFolders) {
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
            }

            if (hasFolders) {
                for (auto& item : folders) {
                    ImGui::PushID(item_id++);
                    drawNode(item);
                    ImGui::PopID();
                }
            } else {
                ImGui::Spacing();
                if (ImGui::Button("Open Folder", btnSize)) { cmd::openFolder(); }
            }

            folders.remove_if([](TreeNode& item) {
                return item.closed;
            });
        }
    private:
        void loadChildreen(TreeNode& parent) {
            parent.childreen.clear();
            for (const auto& child : fs::directory_iterator(parent.path)) {
                auto& path = child.path();
                auto& item = parent.childreen.emplace_back();
                item.folder = fs::is_directory(path);
                item.loaded = false;
                item.closed = false;
                item.expanded = false;
                item.topLevel = false;
                item.path = path;
                item.name = toUTF8(path.filename());
            }

            auto foldersOnTop = [](const TreeNode& left, const TreeNode& right) {
                return left.folder > right.folder;
            };
            std::stable_sort(parent.childreen.begin(), parent.childreen.end(), foldersOnTop);
        }
        void drawNode(TreeNode& node) {
            ImGuiTreeNodeFlags base_flags = ImGuiTreeNodeFlags_DrawLinesNone;
            if (node.expanded) {
                base_flags |= ImGuiTreeNodeFlags_DefaultOpen;
            }

            auto rx = node.topLevel ? ImGui::GetContentRegionAvail().x : 0.f;
            node.expanded = ImGui::TreeNodeEx(node.name.c_str(), base_flags);
            if (node.topLevel) {
                auto& style = ImGui::GetStyle();
                ImGui::SameLine(rx - style.WindowPadding.x);
                if (ImGui::SmallButton("X")) {
                    node.closed = true;
                }
                ImGui::SetItemTooltip("Close");
            }

            if (node.expanded) {
                if (node.folder && !node.loaded) {
                    node.loaded = true;
                    loadChildreen(node);
                }
                for (auto& child : node.childreen) {
                    if (child.folder) {
                        drawNode(child);
                    } else {
                        drawFile(child);
                    }
                }
                ImGui::TreePop();
            }
        }
        void drawFile(TreeNode& node) {
            ImGui::Selectable(node.name.c_str());
            setDragDrop(&node.path, node.name);
        }
        void setDragDrop(fs::path* path, string& tooltip) {
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_None)) {
                auto data = dragDrop::packPath(path);
                ImGui::SetDragDropPayload(dragDrop::PATH_TAG, &data, sizeof(data), ImGuiCond_Once);
                ImGui::Text(tooltip.c_str());
                ImGui::EndDragDropSource();
            }
        }
    };

    struct FrameController {
        Player& player;
        FrameRender& frameRender;
        FrameWindow& frameWindow;
        void linkChildreen();
        void update(const time_point& now);
        void openFile(const string& path);
        void closeFile();
        void togglePause();
        void seekLeft(bool isLong);
        void seekRight(bool isLong);
        void updateCursor(const WorkMode& mode);
    };


    WorkModeHelper workMode;  
    int splitMode = SplitMode::Single;
    bool openedColor = true;
    bool openedKeys = true;
    bool openedWorkspace = true;
    int drawLineWidth = 20;
    float drawLineColor[3] = { 1.0f, 0.0f, 0.0f };
    FrameController* seekTarget = nullptr;
    FrameWindow* singleModeTarget = nullptr;

    static void render();
    static void drawFrame();
    static void drawMainMenuBar(float& height);
    static void drawColorWindow();
    static void drawHotKeysWindow();
    static void setSplitMode(SplitMode mode);
    static void setSeekTarget(FrameController* target, bool hovered);
    static void setLineWidth(int step);
    static void seekLeft(bool isLong);
    static void seekRight(bool isLong);
    static void togglePause();
    static void undoDrawing();
    static void clearDrawing(); 
    static void rotateVideo(float degrees);
    static void saveState(WorkState& ws);
    static void restoreState(const WorkState& ws);
}

Render render;
Player player0;
Player player1;
ui::MainWindow mainWindow;
ui::FileTreeWindow fileTreeWindow;
ui::FrameWindow frameWindow_0("Frame 0", "##frameWindow_0");
ui::FrameWindow frameWindow_1("Frame 1", "##frameWindow_1");
ui::FrameController fc[2] = {
    { player0, render.frames[0], frameWindow_0 },
    { player1, render.frames[1], frameWindow_1 }
};

static void ui::drawFrame() {  

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    auto workSize = ImGui::GetMainViewport()->WorkSize;
    auto winPadding = ImGui::GetStyle().WindowPadding;
    if (!workSize.x || !workSize.y) {
        return;
    }

    float menuHeight = 0.f;
    ui::drawMainMenuBar(menuHeight);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::SetNextWindowPos(ImVec2(0, menuHeight));
    ImGui::SetNextWindowSize(workSize);
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::Begin("Main", nullptr,
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_HorizontalScrollbar
    );

    
    //File Tree
    if(ui::openedWorkspace) {
        ImGui::SetNextWindowBgAlpha(1.0f);
        ImGui::SetNextWindowSizeConstraints(ImVec2(100, -1), ImVec2(workSize.x * 0.5, -1));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, winPadding);
        ImGui::BeginChild("FileTree", ImVec2(250, 0),
            ImGuiChildFlags_Borders |
            ImGuiChildFlags_ResizeX,
            ImGuiWindowFlags_HorizontalScrollbar);

        fileTreeWindow.draw();

        ImGui::PopStyleVar();
        ImGui::EndChild();
        ImGui::SameLine(0.f, 0.f);
    }
    
    auto sz = ImGui::GetContentRegionAvail();
    auto pos = ImGui::GetCursorScreenPos();
    ImGui::End();
    ImGui::PopStyleVar();

    switch (splitMode) {
    case SplitMode::Single: {
        if (singleModeTarget) {
            ImGui::SetNextWindowPos(ImVec2(pos.x, pos.y), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(sz.x, sz.y), ImGuiCond_Always);
            singleModeTarget->draw();
        }
        break;
    }
    case SplitMode::HSplit: {
        ImGui::SetNextWindowPos(ImVec2(pos.x, pos.y), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(0.5f * sz.x, sz.y), ImGuiCond_Always);
        frameWindow_0.draw();

        ImGui::SetNextWindowPos(ImVec2(pos.x + 0.5f * sz.x, pos.y), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(0.5 * sz.x, sz.y), ImGuiCond_Always);
        frameWindow_1.draw();
        break;
    }
    case SplitMode::VSplit: {
        ImGui::SetNextWindowPos(ImVec2(pos.x, pos.y), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(sz.x, sz.y * 0.5f), ImGuiCond_Always);
        frameWindow_0.draw();

        ImGui::SetNextWindowPos(ImVec2(pos.x, pos.y + sz.y * 0.5f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(sz.x, sz.y * 0.5), ImGuiCond_Always);
        frameWindow_1.draw();
        break;
    }
    }

    ui::drawColorWindow();
    ui::drawHotKeysWindow();
}
static void ui::drawMainMenuBar(float& height) {
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Open File", "[CTRL+O]")) { cmd::openFile(); }
            if (ImGui::MenuItem("Open Folder", "[CTRL+K, O]")) { cmd::openFolder(); }
            ImGui::Separator();
            if (ImGui::MenuItem("Quit", "[ALT+Q, Q]")) { cmd::quitProgram(); }
            ImGui::EndMenu();
        }

        
        if (ImGui::BeginMenu("View")) {
            //ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
            //ImGui::PopItemFlag();
            if (ImGui::MenuItem("Workspace", nullptr, openedWorkspace)) { openedWorkspace = !openedWorkspace; }
            if (ImGui::MenuItem("Color", nullptr, openedColor)) { openedColor = !openedColor; }
            if (ImGui::MenuItem("Hot Keys", nullptr, openedKeys)) { openedKeys = !openedKeys; }   
            ImGui::EndMenu();
        }
        
        if (ImGui::BeginMenu("Split")) {
            if (ImGui::MenuItem("Single frame", nullptr, splitMode == SplitMode::Single)) { 
                ui::setSplitMode(SplitMode::Single);
            }
            if (ImGui::MenuItem("Left + Right", nullptr, splitMode == SplitMode::HSplit)) {
                ui::setSplitMode(SplitMode::HSplit);
            }
            if (ImGui::MenuItem("Top + Bottom", nullptr, splitMode == SplitMode::VSplit)) {
                ui::setSplitMode(SplitMode::VSplit);
            }
            ImGui::EndMenu();
        }

       /* if (ImGui::BeginMenu("Presets")) {
            if (ImGui::MenuItem("Landscape [1280x720]")) { mainWindow.setSize(1280, 720); }
            if (ImGui::MenuItem("Portrait [720x1280]")) { mainWindow.setSize(720, 1280); }
            if (ImGui::MenuItem("Square [1080x1080]")) { mainWindow.setSize(1080, 1080); }
            if (ImGui::MenuItem("Square [720x720]")) { mainWindow.setSize(960, 960); }
            ImGui::EndMenu();
        }*/

        height = ImGui::GetWindowSize().y;
        ImGui::EndMainMenuBar();
    }
}
static void ui::drawColorWindow() {
    if (!ui::openedColor) {
        return;
    }

    ImGui::SetNextWindowPos(ImVec2(285, 70), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(460, 100), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Color", &ui::openedColor, ImGuiWindowFlags_NoCollapse)) {
        
        bool changed = false;
        changed |= ImGui::DragInt("Width", &ui::drawLineWidth, 0.5f, 2, 50);
        changed |= ImGui::ColorEdit3("Color", ui::drawLineColor);
        if (changed) {
            fc[0].frameRender.setBrush(ui::drawLineColor, ui::drawLineWidth); //todo: render.setBrush() instead of framecontroller?
            fc[1].frameRender.setBrush(ui::drawLineColor, ui::drawLineWidth); //todo: render.setBrush() --//-- ?
        }
    }
    ImGui::End();
}
static void ui::drawHotKeysWindow() {
    if (!ui::openedKeys) {
        return;
    }


    ImGui::SetNextWindowPos(ImVec2(285, 200), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(460, 350), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Hot Keys", &ui::openedKeys, ImGuiWindowFlags_NoCollapse)) {

        {
            constexpr int w1 = 100;
            ImGui::TextDisabled("[SPACE]");         ImGui::SameLine(w1); ImGui::Text("Play/pause");
            ImGui::TextDisabled("[A] or [LEFT]");   ImGui::SameLine(w1); ImGui::Text("Prev frame");
            ImGui::TextDisabled("[D] or [RIGHT]");  ImGui::SameLine(w1); ImGui::Text("Next frame");
   
            ImGui::TextDisabled("[Z]"); ImGui::SameLine(w1); ImGui::Text("Seek back (?)");  
            ImGui::SetItemTooltip("-0.25s when paused\n-1.00s when normal playing");
        
            ImGui::TextDisabled("[X]"); ImGui::SameLine(w1); ImGui::Text("Seek front (?)");
            ImGui::SetItemTooltip("+0.25s when paused\n+1.00s when normal playing");

            ImGui::TextDisabled("[ESC]"); ImGui::SameLine(w1); ImGui::Text("Clear all drawn");
            ImGui::TextDisabled("[CTRL + Z]"); ImGui::SameLine(w1); ImGui::Text("Clear last drawn");

            ImGui::TextDisabled("[<]"); ImGui::SameLine(w1); ImGui::Text("Rotate -90");
            ImGui::TextDisabled("[>]"); ImGui::SameLine(w1); ImGui::Text("Rotate +90");
        }
        

        ImGui::Separator();
        {
            constexpr int w1 = 150;
            constexpr int w2 = 300;

            ImGui::TextDisabled("[Key 1] or [Key 2]"); 
            ImGui::SameLine(w1); ImGui::Text("Mode 1");
            ImGui::SameLine(w2); ImGui::Text("Mode 2");

            ImGui::TextDisabled("Mouse LEFT");
            ImGui::SameLine(w1); ImGui::Text("Move video");
            ImGui::SameLine(w2); ImGui::Text("Draw points");

            ImGui::TextDisabled("Mouse RIGHT");
            ImGui::SameLine(w1); ImGui::TextDisabled("---");
            ImGui::SameLine(w2); ImGui::Text("Draw lines");

            ImGui::TextDisabled("Mouse WHEEL");
            ImGui::SameLine(w1); ImGui::Text("Zoom video");
            ImGui::SameLine(w2); ImGui::Text("Line width");

            ImGui::TextDisabled("[ALT] + Mouse LEFT");
            ImGui::SameLine(w1); ImGui::Text("Draw points");
            ImGui::SameLine(w2); ImGui::Text("Move video");

            ImGui::TextDisabled("[ALT] + Mouse RIGHT");
            ImGui::SameLine(w1); ImGui::Text("Draw lines");
            ImGui::SameLine(w2); ImGui::TextDisabled("---");

            ImGui::TextDisabled("[ALT] + Mouse WHEEL");
            ImGui::SameLine(w1); ImGui::Text("Line width");
            ImGui::SameLine(w2); ImGui::Text("Zoom video");

        }
    }
    ImGui::End();
}
static void ui::render() {
    //ImGui::ShowDemoWindow();
    //ImGui::DebugTextEncoding("Привет");
    //ImGui::ShowMetricsWindow();

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}
static void ui::setSplitMode(SplitMode mode) {
    splitMode = mode;
    singleModeTarget = nullptr;
    if (mode == SplitMode::Single) {
        if (fc[1].player.ps.started) {
            singleModeTarget = &fc[1].frameWindow;
            fc[0].closeFile();
        } else {
            singleModeTarget = &fc[0].frameWindow;
            fc[1].closeFile();
        }
    }
}
static void ui::setSeekTarget(FrameController* target, bool hovered) {
    if (hovered) {
        seekTarget = target;
    }
    else if (seekTarget == target) {
        seekTarget = nullptr;
    }
}
static void ui::setLineWidth(int step) {
    float delta = step * std::max(1.f, ui::drawLineWidth * 0.2f);
    ui::drawLineWidth += delta;
}
static void ui::seekLeft(bool isLong) {
    if (ui::seekTarget) {
        ui::seekTarget->seekLeft(isLong);
    }
    else {
        fc[0].seekLeft(isLong);
        fc[1].seekLeft(isLong);
    }
}
static void ui::seekRight(bool isLong) {
    if (ui::seekTarget) {
        ui::seekTarget->seekRight(isLong);
    } else {
        fc[0].seekRight(isLong);
        fc[1].seekRight(isLong);
    }
}
static void ui::togglePause() {
    if (ui::seekTarget) {
        ui::seekTarget->togglePause();
    }
    else {
        auto& p0 = fc[0].player;
        auto& p1 = fc[1].player;
        bool paused = !p0.ps.paused || !p1.ps.paused;
        if (!p0.eof()) {
            p0.pause(paused);
        }
        if (!p1.eof()) {
            p1.pause(paused);
        }
    }
}
static void ui::undoDrawing() {
    
    if (fc[0].frameWindow.hovered()) {
        fc[0].frameRender.undoDrawing();
    }
    if (fc[1].frameWindow.hovered()) {
        fc[1].frameRender.undoDrawing();
    }
}
static void ui::clearDrawing() {
    if (fc[0].frameWindow.hovered()) {
        fc[0].frameRender.clearDrawing();
    }
    if (fc[1].frameWindow.hovered()) {
        fc[1].frameRender.clearDrawing();
    }
}
static void ui::rotateVideo(float degrees) {
    if (fc[0].frameWindow.hovered()) {
        fc[0].frameRender.cam.rotate(degrees);
    }
    if (fc[1].frameWindow.hovered()) {
        fc[1].frameRender.cam.rotate(degrees);
    }
}
static void ui::saveState(WorkState& ws) {
    ws.openedColor      = ui::openedColor;
    ws.openedKeys       = ui::openedKeys;
    ws.openedWorkspace  = ui::openedWorkspace;
    ws.splitMode        = ui::splitMode;
    ws.drawLineWidth    = ui::drawLineWidth;
    ws.drawLineColor[0] = ui::drawLineColor[0];
    ws.drawLineColor[1] = ui::drawLineColor[1];
    ws.drawLineColor[2] = ui::drawLineColor[2];
}
static void ui::restoreState(const WorkState& ws) {
    ui::openedColor      = ws.openedColor;
    ui::openedKeys       = ws.openedKeys;
    ui::openedWorkspace  = ws.openedWorkspace;
    ui::splitMode        = ws.splitMode;
    ui::drawLineWidth    = ws.drawLineWidth;
    ui::drawLineColor[0] = ws.drawLineColor[0];
    ui::drawLineColor[1] = ws.drawLineColor[1];
    ui::drawLineColor[2] = ws.drawLineColor[2];

    if (splitMode == SplitMode::Single) {
        singleModeTarget = &fc[0].frameWindow;
    }
}


static void cmd::openFile() {
    string path;
    if (nfd::showNativeFileDialog(path, false)) {
        fileTreeWindow.openFile(path);
    }
}
static void cmd::openFolder() {
    string path;
    if (nfd::showNativeFileDialog(path, true)) {
        fileTreeWindow.openFolder(path);
    }
}
static void cmd::quitProgram() {
    mainWindow.close();
}
static void reshapeCallback(GLFWwindow*, int w, int h) {
    mainWindow.reshape(w, h);
}
static void mouseCallback(FrameRender& frame, int mx, int my) {

    ImGuiIO& io = ImGui::GetIO();
    const int& dx = io.MouseDelta.x;
    const int& dy = io.MouseDelta.y;
    const bool hasDelta = dx || dy;

    const auto& workMode = ui::workMode.get();
    if (workMode == ui::WorkMode::MoveVideo) {

        if (io.MouseWheel) {
            bool ctrl = ImGui::IsKeyDown(ImGuiMod_Ctrl);
            float value = ctrl ? (io.MouseWheel * 0.25f) : io.MouseWheel;
            frame.zoomCam(value);
        }

        if (hasDelta) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                frame.moveCam(dx, dy);
            } else {
                frame.moveCursor(mx, my);
            }
        }
    }
    else if (workMode == ui::WorkMode::DrawLines) {

        if (io.MouseWheel) {
            ui::setLineWidth(io.MouseWheel);
            //todo: refactoring?
            fc[0].frameRender.setBrush(ui::drawLineColor, ui::drawLineWidth);
            fc[1].frameRender.setBrush(ui::drawLineColor, ui::drawLineWidth);
        }

        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            DrawType drawMode =
                ImGui::IsMouseDown(ImGuiMouseButton_Left) ? DrawType::Points :
                ImGui::IsMouseDown(ImGuiMouseButton_Right) ? DrawType::Segments : 
                DrawType::None;
            frame.drawStart(mx, my, drawMode);
        }
        else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            frame.drawStop(mx, my);
        }
        else if (hasDelta) {
            bool needDraw = ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Right);
            if (needDraw) {
                frame.drawNext(mx, my);
            }
            frame.moveCursor(mx, my);
        }
    }
}
static void keyCallback(GLFWwindow* window, int keyCode, int scanCode, int action, int mods) {
    using namespace io;
    using namespace io::keyboard;

    if (ImGui::GetIO().WantCaptureKeyboard) {
        return;
    }
    
    const KeyEvent& key = keyboard::create(keyCode, action, mods);
    if (key.pressed(R)) {
        std::cout << "Reload shaders" << std::endl;
        render.reloadShaders();
    }
    else if (key.pressed(SPACE) || key.is(Mod::ALT, SPACE)) {
        ui::togglePause();
    }
    else if (key.pressed(LEFT) || key.pressed(A)) {
        ui::seekLeft(false);
    }
    else if (key.pressed(RIGHT) || key.pressed(D)) {
        ui::seekRight(false);
    }
    else if (key.pressed(Z)) {
        ui::seekLeft(true);
    }
    else if (key.pressed(X)) {
        ui::seekRight(true);
    }
    else if (key.pressed(ESC)) {
        ui::clearDrawing();
    }
    else if (key.pressed(COMMA)) {
        ui::rotateVideo(-90);
    }
    else if (key.pressed(PERIOD)) {
        ui::rotateVideo(90);
    }
    else if (key.is(Mod::ALT, Q, Q)) {
        cmd::quitProgram();
    }
    else if (key.is(Mod::CONTROL, K, O)) {
        cmd::openFolder();
    }
    else if (key.is(Mod::CONTROL, O)) {
        cmd::openFile();
    }
    else if (key.is(Mod::CONTROL, Z)) {
        ui::undoDrawing();
    }
    else if (key.pressed(KEY_1)) {
        ui::workMode.set(ui::WorkMode::MoveVideo);
        //todo: refactoring?
        fc[0].updateCursor(ui::workMode.get());
        fc[1].updateCursor(ui::workMode.get());
    }
    else if (key.pressed(KEY_2)) {
        ui::workMode.set(ui::WorkMode::DrawLines);
        //todo: refactoring?
        fc[0].updateCursor(ui::workMode.get());
        fc[1].updateCursor(ui::workMode.get());
    }
    else if (key.is(LEFT_ALT) && action != Action::REPEAT) {
        ui::workMode.holdAlt(action == Action::PRESS);
        //todo: refactoring?
        fc[0].updateCursor(ui::workMode.get());
        fc[1].updateCursor(ui::workMode.get());
    }
}
static bool loadGLES(GLFWwindow* window) {
    glfwMakeContextCurrent(window);
    if (!gladLoadGLES2Loader((GLADloadproc)glfwGetProcAddress)) {
        std::cout << "Failed to load GLES2" << std::endl;
        return false;
    }
    
    printf("GL_VERSION: %s\n", glGetString(GL_VERSION));
    return true;
}
static void initWindow(GLFWwindow* window) {
    glfwWindowHint(GLFW_DEPTH_BITS, 16);
    glfwWindowHint(GLFW_DOUBLEBUFFER, GL_TRUE);
    glfwSetKeyCallback(window, keyCallback);
    glfwSetFramebufferSizeCallback(window, reshapeCallback);
    glfwSetWindowPos(window, 400, 200);
    glfwSwapInterval(1);
    glfwSetTime(0.0);
}
static void initImGui(GLFWwindow* window) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGui_ImplGlfw_InitForOpenGL(window, true); // Second param install_callback=true will install GLFW callbacks and chain to existing ones.
    ImGui_ImplOpenGL3_Init();

    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->AddFontFromFileTTF(resources::font, 14);
    io.Fonts->Build();   
}
static void destroyImGui() {
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
}
static void saveWorkspace() {
    WorkState ws;
    mainWindow.saveState(ws);
    fileTreeWindow.saveState(ws);
    ui::saveState(ws);
    ws.save(resources::workspace);
}
static void loadWorkspace() {

    WorkState ws;
    if (ws.load(resources::workspace)) {
        mainWindow.restoreState(ws);
        fileTreeWindow.restoreState(ws);
        ui::restoreState(ws);
    }

    //todo: make more clean
    render.frames[0].setBrush(ui::drawLineColor, ui::drawLineWidth);
    render.frames[1].setBrush(ui::drawLineColor, ui::drawLineWidth);
}


void ui::FrameController::linkChildreen() {
    frameWindow.hoverFrameFn = [this](bool hovered) {
        frameRender.drawReset();
        frameRender.showCursor(hovered && ui::workMode.get() == DrawLines);
    };
    frameWindow.hoverSlideFn = [this](bool hovered) {
        ui::setSeekTarget(this, hovered);
    };
    frameWindow.mouseFn = [this](int mx, int my) {
        mouseCallback(frameRender, mx, my);
    };
    frameWindow.slideFn = [this](float progress, bool hold) {
        player.seekProgress(progress, hold);
    };
    frameWindow.reshapeFn = [this](const ImVec2& size) {
        frameRender.reshape(size.x, size.y);
    };
    frameWindow.acceptDropFn = [this](const string& path) {
        this->openFile(path);
    };
    frameWindow.closeFn = [this]() {
        this->closeFile();
    };
    frameWindow.setTextureID(frameRender.fb.tid);
}
void ui::FrameController::update(const time_point& now) {
   
    if (player.hasUpdate(now)) {
        const RGBFrame* rgb = player.currentFrame();
        if (rgb) {
            frameRender.updateTexture(rgb->width, rgb->height, rgb->pixels);
        }
        frameWindow.setProgress(player.ps.progress, player.ps.seconds);

        //todo: do this after two updates
        if (player.eof() && ui::splitMode != SplitMode::Single && ui::seekTarget == nullptr) {
            if (&player == &fc[0].player) {
                fc[1].player.pause(true);
            }
            if (&player == &fc[1].player) {
                fc[0].player.pause(true);
            }
        }
    }
    

}
void ui::FrameController::openFile(const string& path) {
    if (player.start(path.c_str())) {
        const auto fileName = fs::path(path).filename().string();
        const auto& info = player.info;
        frameRender.clearDrawing();
        frameRender.createTexture(info.width, info.height);
        frameWindow.setVideo(true);
        frameWindow.setName(fileName.c_str());
        cout << "File open - ok: " << path << endl;
    }
    else {
        std::cout << "File open - error" << std::endl;
    }
}
void ui::FrameController::closeFile() {
    player.stop();
    frameRender.clearDrawing();
    frameRender.clearTexture();
    frameWindow.setVideo(false);
    frameWindow.setName(nullptr);
}
void ui::FrameController::togglePause() {
    bool newValue = !(player.ps.paused);
    player.pause(newValue);
}
void ui::FrameController::seekLeft(bool isLong) {
    player.seekLeft(isLong);
}
void ui::FrameController::seekRight(bool isLong) {
    player.seekRight(isLong);
}
void ui::FrameController::updateCursor(const WorkMode& mode) {
    frameRender.showCursor(frameWindow.frameHovered && mode == DrawLines);
}

int main(int argc, char* argv[]) {
    if (!glfwInit()) {
        std::cout << "glfwInit error" << std::endl;
        return -1;
    }

    loadWorkspace();
    
    GLFWwindow* window = mainWindow.create();
    if (!window) {
        std::cout << "glfwCreateWindow error" << std::endl;
        glfwTerminate();
        return -1;
    }
   
    if (!loadGLES(window)) {
        glfwTerminate();
        return -1;
    }
    render.createShaders();
    render.createFrameBuffers();
    initWindow(window);
    initImGui(window);    
    fc[0].linkChildreen();
    fc[1].linkChildreen();

    while (!glfwWindowShouldClose(window)) {

        auto now = steady_clock::now();
        fc[0].update(now);
        fc[1].update(now); 

        glClearColor(0.1f, 0.1f, 0.15f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        ui::drawFrame();
        render.renderFrames();
        ui::render();

        glFlush();
        glfwSwapBuffers(window);
        glfwPollEvents();
    }

    saveWorkspace();
    player0.stop();
    player1.stop();
    render.destroyFrames();
    render.destroyShaders();
    render.destroyFrameBuffers();
    destroyImGui();
    glfwTerminate();
	return 0;
}
