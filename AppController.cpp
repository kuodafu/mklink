#include "AppController.h"

#include "FileTreeModel.h"
#include "LinkService.h"
#include "LinkStorage.h"
#include "LinkTypes.h"

#include <control/CButton.h>
#include <control/CListView.h>
#include <control/CStatic.h>
#include <control/CTab.h>
#include <control/CTreeListViewCtrl.h>
#include <CFileDialogCom.h>
#include <locatfile.h>

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace file_link
{
namespace
{
enum ControlId : int
{
    IdSourceEdit = 1001,  // 链接路径（A，程序继续读取的位置）
    IdTargetEdit,        // 实际存储路径（B，数据所在的位置）
    IdSourceFile,        // A 路径“文件...”按钮
    IdSourceFolder,      // A 路径“目录...”按钮
    IdTargetFile,        // B 路径“文件...”按钮
    IdTargetFolder,      // B 路径“目录...”按钮
    IdCreateLink,        // “创建链接”按钮
    IdMoveAndLink,       // “移动数据并创建链接”按钮
    IdCheckUsage,        // “检查文件占用”按钮
    IdRefreshTree,       // “刷新目录”按钮
    IdTab,               // “目录内容 / 历史链接”标签页
    IdSourceTree,        // “A 路径内容”树形列表
    IdTargetTree,        // “B 路径内容”树形列表
    IdHistoryList,       // “历史链接”列表
    IdDeleteHistory,     // “删除记录”按钮
    IdOpenHistory,       // “打开路径”按钮
    IdLocateTreePath,    // “定位目录”右键菜单
    IdStatus,            // 底部状态栏
};

constexpr UINT_PTR SettingsSaveTimer = 1;
constexpr UINT SettingsSaveDelayMs = 400;

/**
 * @brief 创建并初始化一个文件内容树表。
 * @param tree 接收所创建窗口的 CommonCode 树表对象。
 * @param parent 父窗口。
 * @param instance 应用实例。
 * @param id 控件 ID。
 * @return 控件及全部显示列创建成功时返回 true。
 */
bool CreateTreeList(kuodafu::TreeListViewCtrl& tree, HWND parent, HINSTANCE instance, int id)
{
    HWND treeWindow = CreateWindowExW(WS_EX_CLIENTEDGE, TREELISTVIEW_CLASSW, L"",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS
                                      | TLVS_HASLINES | TLVS_HASBUTTONS | TLVS_FULLROWSELECT | TLVS_TRACKSELECT,
                                      0, 0, 0, 0, parent,
                                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
    if (!treeWindow)
    {
        return false;
    }
    tree.Attach(treeWindow);
    tree.SetExtendedStyle(TLVS_EX_GRIDLINES | TLVS_EX_DOUBLEBUFFER | TLVS_EX_HEADER,
        TLVS_EX_GRIDLINES | TLVS_EX_DOUBLEBUFFER | TLVS_EX_HEADER);
    return tree.InsertColumn(0, 220, TLVCFMT_LEFT, 0, 80, 0, L"文件名") >= 0 &&
        tree.InsertColumn(1, 380, TLVCFMT_LEFT, 0, 80, 0, L"路径") >= 0 &&
        tree.InsertColumn(2, 110, TLVCFMT_RIGHT, 0, 60, 0, L"大小") >= 0 &&
        tree.InsertColumn(3, 155, TLVCFMT_LEFT, 0, 120, 0, L"修改时间") >= 0;
}

/**
 * @brief 判断历史记录的链接路径当前是否仍存在。
 * @param record 要检查的记录。
 * @return 可访问时返回“可用”，否则返回“链接丢失”。
 */
const wchar_t* GetRecordStatus(const LinkRecord& record)
{
    return GetFileAttributesW(record.linkPath.c_str()) == INVALID_FILE_ATTRIBUTES ? L"链接丢失" : L"可用";
}
}

struct AppController::Controls
{
    kuodafu::CStatic sourceLabel;                // A 路径编辑框前的说明文本。
    kuodafu::CEdit sourceEdit;                   // 输入程序继续读取位置的 A 路径。
    kuodafu::CButton sourceFileButton;           // 为 A 路径选择文件的“文件...”按钮。
    kuodafu::CButton sourceFolderButton;         // 为 A 路径选择目录的“目录...”按钮。
    kuodafu::CStatic targetLabel;                // B 路径编辑框前的说明文本。
    kuodafu::CEdit targetEdit;                   // 输入数据实际存储位置的 B 路径。
    kuodafu::CButton targetFileButton;           // 为 B 路径选择文件的“文件...”按钮。
    kuodafu::CButton targetFolderButton;         // 为 B 路径选择目录的“目录...”按钮。
    kuodafu::CButton createLinkButton;           // 执行“创建链接”命令的按钮。
    kuodafu::CButton moveAndLinkButton;          // 执行“移动数据并创建链接”命令的按钮。
    kuodafu::CButton checkUsageButton;           // 执行“检查文件占用”命令的按钮。
    kuodafu::CButton refreshTreeButton;          // 同时刷新 A、B 路径内容的按钮。
    kuodafu::CTab tab;                           // 在目录内容和历史链接之间切换的标签页。
    kuodafu::CStatic sourceTreeLabel;            // 上方 A 路径内容树表的标题。
    kuodafu::TreeListViewCtrl sourceTree;        // 展示 A 路径内容的树表控件。
    kuodafu::CStatic targetTreeLabel;            // 下方 B 路径内容树表的标题。
    kuodafu::TreeListViewCtrl targetTree;        // 展示 B 路径内容的树表控件。
    kuodafu::CListView history;                  // 展示链接创建历史的列表控件。
    kuodafu::CButton openHistoryButton;          // 打开选中历史链接路径的按钮。
    kuodafu::CButton deleteHistoryButton;        // 删除选中历史记录的按钮。
    kuodafu::CStatic status;                     // 展示最近操作结果的底部状态文本。
    FileTreeModel sourceTreeModel;               // 保存 A 路径树表的虚拟节点数据。
    FileTreeModel targetTreeModel;               // 保存 B 路径树表的虚拟节点数据。
    LinkStorage storage;                         // 负责配置和链接历史的 JSON 持久化。
    std::vector<LinkRecord> records;             // 保存当前已加载的链接历史记录。
    LinkSettings settings;                       // 保存 A、B 路径编辑框的配置值。
    std::wstring sourceDisplayText;              // 暂存 A 路径树表通知返回的单元格文本。
    std::wstring targetDisplayText;              // 暂存 B 路径树表通知返回的单元格文本。
    bool restoringSettings{};                    // 标记正在恢复配置，避免触发重复保存。
};

AppController::AppController(HWND window, HINSTANCE instance) : m_window(window), m_instance(instance)
{
}

AppController::~AppController()
{
    if (m_controls)
    {
        // 子窗口在 WM_NCDESTROY 前已销毁，先解绑句柄以避免基础封装访问失效窗口。
        m_controls->sourceTree.Detach();
        m_controls->targetTree.Detach();
    }
    delete m_controls;
    kuodafu::TreeListViewCtrl::Unregister(m_instance);
}

bool AppController::Initialize()
{
    m_controls = new (std::nothrow) Controls();
    if (!m_controls)
    {
        return false;
    }

    INITCOMMONCONTROLSEX commonControls{ sizeof(commonControls), ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&commonControls);
    if (!kuodafu::TreeListViewCtrl::Register(m_instance))
    {
        return false;
    }

    const DWORD labelStyle = WS_VISIBLE | SS_CENTERIMAGE;
    const DWORD editStyle = WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL;
    const DWORD buttonStyle = WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON;
    if (!m_controls->sourceLabel.create(0, L"链接路径（A，程序继续读取的位置）", labelStyle,
            0, 0, 0, 0, m_window) ||
        !m_controls->sourceEdit.create(0, L"", editStyle,
            0, 0, 0, 0, m_window, IdSourceEdit) ||
        !m_controls->sourceFileButton.create(0, L"文件...", buttonStyle,
            0, 0, 0, 0, m_window, IdSourceFile) ||
        !m_controls->sourceFolderButton.create(0, L"目录...", buttonStyle,
            0, 0, 0, 0, m_window, IdSourceFolder) ||
        !m_controls->targetLabel.create(0, L"实际存储路径（B，数据所在的位置）", labelStyle,
            0, 0, 0, 0, m_window) ||
        !m_controls->targetEdit.create(0, L"", editStyle,
            0, 0, 0, 0, m_window, IdTargetEdit) ||
        !m_controls->targetFileButton.create(0, L"文件...", buttonStyle,
            0, 0, 0, 0, m_window, IdTargetFile) ||
        !m_controls->targetFolderButton.create(0, L"目录...", buttonStyle,
            0, 0, 0, 0, m_window, IdTargetFolder) ||
        !m_controls->createLinkButton.create(0, L"创建链接", WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            0, 0, 0, 0, m_window, IdCreateLink) ||
        !m_controls->moveAndLinkButton.create(0, L"移动数据并创建链接", buttonStyle,
            0, 0, 0, 0, m_window, IdMoveAndLink) ||
        !m_controls->checkUsageButton.create(0, L"检查文件占用", buttonStyle,
            0, 0, 0, 0, m_window, IdCheckUsage) ||
        !m_controls->refreshTreeButton.create(0, L"刷新目录", buttonStyle,
            0, 0, 0, 0, m_window, IdRefreshTree))
    {
        return false;
    }
    m_controls->moveAndLinkButton.hide();
    if (!m_controls->tab.create(0, L"", WS_VISIBLE | WS_TABSTOP,
            0, 0, 0, 0, m_window, IdTab) ||
        m_controls->tab.InsertItem(0, L"目录内容") < 0 ||
        m_controls->tab.InsertItem(1, L"历史链接") < 0 ||
        !m_controls->sourceTreeLabel.create(0, L"A 路径内容", labelStyle,
            0, 0, 0, 0, m_window) ||
        !CreateTreeList(m_controls->sourceTree, m_window, m_instance, IdSourceTree) ||
        !m_controls->targetTreeLabel.create(0, L"B 路径内容", labelStyle,
            0, 0, 0, 0, m_window) ||
        !CreateTreeList(m_controls->targetTree, m_window, m_instance, IdTargetTree))
    {
        return false;
    }

    if (!m_controls->history.create(WS_EX_CLIENTEDGE, L"",
                                    WS_TABSTOP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                    0, 0, 0, 0, m_window, IdHistoryList) ||
        !m_controls->openHistoryButton.create(0, L"打开路径", WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 0, m_window, IdOpenHistory) ||
        !m_controls->deleteHistoryButton.create(0, L"删除记录", WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 0, m_window, IdDeleteHistory) ||
        !m_controls->status.create(0, L"就绪。选择 A、B 路径后可以创建链接或迁移数据。", WS_VISIBLE | SS_LEFTNOWORDWRAP, 0, 0, 0, 0, m_window, IdStatus))
    {
        return false;
    }
    m_controls->history.SetListStyle(LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    m_controls->history.InsertColumn(0, L"链接路径", 260);
    m_controls->history.InsertColumn(1, L"实际存储路径", 260);
    m_controls->history.InsertColumn(2, L"类型", 75);
    m_controls->history.InsertColumn(3, L"创建时间", 145);
    m_controls->history.InsertColumn(4, L"状态", 85);

    std::wstring storageError;
    if (!m_controls->storage.Load(m_controls->records, m_controls->settings, storageError))
    {
        SetStatus(storageError);
    }

    //SetWindowPos(m_controls->sourceTree, HWND_TOP);
    SetWindowPos(m_controls->tab, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE);

    RestoreSettings();
    RefreshHistoryList();
    ShowPage(0);
    Layout();
    return true;
}

LRESULT AppController::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_SIZE:
        Layout();
        return 0;
    case WM_COMMAND:
        if (m_controls && m_controls->restoringSettings == false)
        {
            const WORD id = LOWORD(wParam);
            const WORD notification = HIWORD(wParam);
            if ((id == IdSourceEdit || id == IdTargetEdit) && notification == EN_CHANGE)
            {
                ScheduleSettingsSave();
                return 0;
            }
        }
        ExecuteCommand(LOWORD(wParam));
        return 0;
    case WM_TIMER:
        if (wParam == SettingsSaveTimer)
        {
            KillTimer(m_window, SettingsSaveTimer);
            SaveCurrentSettings(false);
            return 0;
        }
        break;
    case WM_CTLCOLORSTATIC:
    {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkColor(dc, RGB(255, 255, 255));
        SetTextColor(dc, RGB(0, 0, 0));
        return reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
    }
    case WM_NOTIFY:
    {
        const NMHDR* header = reinterpret_cast<const NMHDR*>(lParam);
        if (header && header->idFrom == IdTab && header->code == TCN_SELCHANGE)
        {
            ShowPage(m_controls->tab.GetCurSel());
            return 0;
        }
        if (header && header->idFrom == IdSourceTree && header->code == TLVN_GETDISPINFO)
        {
            ProvideTreeDisplayInfo(true, reinterpret_cast<void*>(lParam));
            return 0;
        }
        if (header && header->idFrom == IdTargetTree && header->code == TLVN_GETDISPINFO)
        {
            ProvideTreeDisplayInfo(false, reinterpret_cast<void*>(lParam));
            return 0;
        }
        if (header && header->idFrom == IdSourceTree && header->code == TLVN_RCLICK)
        {
            ShowTreeContextMenu(true, reinterpret_cast<void*>(lParam));
            return 0;
        }
        if (header && header->idFrom == IdTargetTree && header->code == TLVN_RCLICK)
        {
            ShowTreeContextMenu(false, reinterpret_cast<void*>(lParam));
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        if (m_controls)
        {
            KillTimer(m_window, SettingsSaveTimer);
            SaveCurrentSettings(false);
        }
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(m_window, message, wParam, lParam);
}

void AppController::Layout()
{
    if (!m_controls)
    {
        return;
    }
    RECT client{};
    GetClientRect(m_window, &client);
    const int width = client.right;
    const int height = client.bottom;
    const int margin = 12;
    const int labelWidth = 220;
    const int buttonWidth = 78;
    const int rowHeight = 26;
    const int editWidth = (std::max)(120, width - margin * 2 - labelWidth - buttonWidth * 2 - 12);
    const int inputX = margin + labelWidth;
    const int fileButtonX = inputX + editWidth + 4;
    const int folderButtonX = fileButtonX + buttonWidth + 4;

    int y = margin;
    m_controls->sourceLabel.Move(margin, y, labelWidth - 8, rowHeight);
    m_controls->sourceEdit.Move(inputX, y, editWidth, rowHeight);
    m_controls->sourceFileButton.Move(fileButtonX, y, buttonWidth, rowHeight);
    m_controls->sourceFolderButton.Move(folderButtonX, y, buttonWidth, rowHeight);
    y += rowHeight + 8;
    m_controls->targetLabel.Move(margin, y, labelWidth - 8, rowHeight);
    m_controls->targetEdit.Move(inputX, y, editWidth, rowHeight);
    m_controls->targetFileButton.Move(fileButtonX, y, buttonWidth, rowHeight);
    m_controls->targetFolderButton.Move(folderButtonX, y, buttonWidth, rowHeight);
    y += rowHeight + 10;
    m_controls->createLinkButton.Move(inputX, y, 108, rowHeight);
    if (0)
    {
        m_controls->moveAndLinkButton.Move(inputX + 116, y, 160, rowHeight);
        m_controls->checkUsageButton.Move(inputX + 284, y, 116, rowHeight);
        m_controls->refreshTreeButton.Move(inputX + 408, y, 98, rowHeight);
    }
    else
    {
        m_controls->checkUsageButton.Move(inputX + 116, y, 116, rowHeight);
        m_controls->refreshTreeButton.Move(inputX + 240, y, 98, rowHeight);
    }
    y += rowHeight + 12;

    const int statusHeight = 25;
    const int tabHeight = (std::max)(160, height - y - statusHeight - margin);
    m_controls->tab.Move(margin, y, width - margin * 2, tabHeight);
    RECT page{};
    m_controls->tab.GetClientRect(&page);
    TabCtrl_AdjustRect(m_controls->tab.GetWindow(), FALSE, &page);
    MapWindowPoints(m_controls->tab.GetWindow(), m_window, reinterpret_cast<POINT*>(&page), 2);
    const int pageWidth = (std::max)(0, static_cast<int>(page.right - page.left));
    const int pageHeight = (std::max)(0, static_cast<int>(page.bottom - page.top));
    const int treeLabelHeight = pageHeight >= 80 ? 22 : 0;
    const int treeGap = pageHeight >= 80 ? 8 : 0;
    const int totalTreeHeight = (std::max)(0, pageHeight - treeLabelHeight * 2 - treeGap);
    const int sourceTreeHeight = totalTreeHeight / 2;
    const int targetLabelY = page.top + treeLabelHeight + sourceTreeHeight + treeGap;

    // 目录内容页按上 A、下 B 排列，两边始终平分当前可用高度。
    m_controls->sourceTreeLabel.Move(page.left, page.top, pageWidth, treeLabelHeight);
    m_controls->sourceTree.Move(page.left, page.top + treeLabelHeight, pageWidth, sourceTreeHeight);
    m_controls->targetTreeLabel.Move(page.left, targetLabelY, pageWidth, treeLabelHeight);
    m_controls->targetTree.Move(page.left, targetLabelY + treeLabelHeight,
        pageWidth, totalTreeHeight - sourceTreeHeight);

    const int actionHeight = rowHeight + 8;
    m_controls->history.Move(page.left, page.top, pageWidth,
        (std::max)(40, pageHeight - actionHeight));
    m_controls->openHistoryButton.Move(page.left, page.bottom - rowHeight, 98, rowHeight);
    m_controls->deleteHistoryButton.Move(page.left + 106, page.bottom - rowHeight, 98, rowHeight);
    m_controls->status.Move(margin, height - statusHeight, width - margin * 2, statusHeight);
}

void AppController::ExecuteCommand(WORD command)
{
    switch (command)
    {
    case IdSourceFile: // A 路径“文件...”按钮
        PickFile(m_controls->sourceEdit, L"选择链接路径中的文件");
        break;
    case IdSourceFolder: // A 路径“目录...”按钮
        PickFolder(m_controls->sourceEdit, L"选择链接路径中的目录");
        break;
    case IdTargetFile: // B 路径“文件...”按钮
        PickFile(m_controls->targetEdit, L"选择实际存储文件");
        break;
    case IdTargetFolder: // B 路径“目录...”按钮
        PickFolder(m_controls->targetEdit, L"选择实际存储目录");
        break;
    case IdCreateLink: // “创建链接”按钮
        CreateLink(false);
        break;
    case IdMoveAndLink: // “移动数据并创建链接”按钮
        CreateLink(true);
        break;
    case IdCheckUsage: // “检查文件占用”按钮
        CheckSourcePathUsage();
        break;
    case IdRefreshTree: // “刷新目录”按钮
        RefreshTree();
        break;
    case IdDeleteHistory: // “删除记录”按钮
        DeleteSelectedHistoryRecord();
        break;
    case IdOpenHistory: // “打开路径”按钮
        OpenSelectedHistoryPath();
        break;
    default:
        break;
    }
}

void AppController::PickFile(kuodafu::CEdit& edit, const wchar_t* title)
{
    std::wstring selected;
    {
        CFileDialog_Com dialog;
        selected = dialog.open(m_window, L"所有文件\0*.*\0\0", 0, title, nullptr, nullptr, L"选择", FOS_FILEMUSTEXIST);
    }
    // CFileDialog_Com 在构造中调用 CoInitialize；主线程已初始化为 STA，这里配对释放该层引用。
    CoUninitialize();
    if (!selected.empty())
    {
        edit.SetWindowTextW(selected.c_str());
        ScheduleSettingsSave();
        RefreshTree();
    }
}

void AppController::PickFolder(kuodafu::CEdit& edit, const wchar_t* title)
{
    std::wstring selected;
    {
        CFileDialog_Com dialog;
        selected = dialog.openFolder(m_window, nullptr, 0, title, nullptr, nullptr, nullptr, L"选择");
    }
    // 与 PickFile 相同，保持 CFileDialog_Com 内部 COM 初始化次数平衡。
    CoUninitialize();
    if (!selected.empty())
    {
        edit.SetWindowTextW(selected.c_str());
        ScheduleSettingsSave();
        RefreshTree();
    }
}

void AppController::RefreshTree()
{
    const std::wstring sourcePath = m_controls->sourceEdit.GetTextW();
    const std::wstring targetPath = m_controls->targetEdit.GetTextW();


    m_controls->targetTreeLabel.SetWindowTextW((L"A路径  \"" + targetPath + L"\"  内容: ").c_str());
    m_controls->sourceTreeLabel.SetWindowTextW((L"B路径  \"" + sourcePath + L"\"  内容: ").c_str());

    std::wstring sourceError;
    std::wstring targetError;
    const bool sourceLoaded = RefreshTreePane(true, sourcePath, sourceError);
    const bool targetLoaded = RefreshTreePane(false, targetPath, targetError);

    if (sourceLoaded && targetLoaded && sourceError.empty() && targetError.empty())
    {
        SetStatus(L"A、B 路径内容已刷新。");
        return;
    }

    // 两个树表独立加载，一个路径失败时仍保留另一个路径已经成功读取的内容。
    std::wstring status = sourceLoaded
        ? (sourceError.empty() ? L"A 路径已刷新。" : L"A 路径已刷新，但有部分内容无法读取：" + sourceError)
        : L"A 路径刷新失败：" + sourceError;
    status += targetLoaded
        ? (targetError.empty() ? L" B 路径已刷新。" : L" B 路径已刷新，但有部分内容无法读取：" + targetError)
        : L" B 路径刷新失败：" + targetError;
    SetStatus(status);
}

bool AppController::RefreshTreePane(bool sourceTree, const std::wstring& path, std::wstring& error)
{
    FileTreeModel& model = sourceTree ? m_controls->sourceTreeModel : m_controls->targetTreeModel;
    kuodafu::TreeListViewCtrl& tree = sourceTree ? m_controls->sourceTree : m_controls->targetTree;
    if (!model.Load(path, error))
    {
        tree.DeleteAllItems();
        return false;
    }
    PopulateTree(sourceTree);
    return true;
}

void AppController::PopulateTree(bool sourceTree)
{
    kuodafu::TreeListViewCtrl& tree = sourceTree ? m_controls->sourceTree : m_controls->targetTree;
    FileTreeModel& model = sourceTree ? m_controls->sourceTreeModel : m_controls->targetTreeModel;
    tree.DeleteAllItems();
    const std::size_t root = model.RootIndex();
    if (root != static_cast<std::size_t>(-1))
    {
        InsertTreeNode(sourceTree, root, nullptr);
    }
}

void* AppController::InsertTreeNode(bool sourceTree, std::size_t index, void* parent)
{
    kuodafu::TreeListViewCtrl& tree = sourceTree ? m_controls->sourceTree : m_controls->targetTree;
    FileTreeModel& model = sourceTree ? m_controls->sourceTreeModel : m_controls->targetTreeModel;
    const FileTreeNode* node = model.GetNode(index);
    if (!node)
    {
        return nullptr;
    }
    // 控件只保存稳定索引与父子关系；所有文本由 TLVN_GETDISPINFO 从模型按需读取。
    const UINT state = node->isDirectory ? TLVIS_EXPANDED : 0;
    HTLVITEM item = tree.InsertItem(reinterpret_cast<HTLVITEM>(parent), static_cast<LPARAM>(index + 1),
        state, 0xFFFFFFFFU, 0, node->children.empty() ? 0 : 1);
    if (!item)
    {
        return nullptr;
    }
    for (const std::size_t child : node->children)
    {
        InsertTreeNode(sourceTree, child, item);
    }
    return item;
}

void AppController::ProvideTreeDisplayInfo(bool sourceTree, void* notification)
{
    auto* info = static_cast<NMTLVGETDISPINFO*>(notification);
    if (!info || (info->requestMask & TLVDIF_TEXT) == 0 || info->item.isVirtualSubItem || info->item.lParam == 0)
    {
        return;
    }
    FileTreeModel& model = sourceTree ? m_controls->sourceTreeModel : m_controls->targetTreeModel;
    std::wstring& displayText = sourceTree ? m_controls->sourceDisplayText : m_controls->targetDisplayText;
    const std::size_t index = static_cast<std::size_t>(info->item.lParam - 1);
    displayText = model.GetCellText(index, info->iSubItem);
    info->pszText = displayText.c_str();
    info->cchText = static_cast<int>(displayText.size());
    info->mask |= TLVDIF_TEXT;
}

void AppController::RefreshHistoryList()
{
    m_controls->history.DeleteAllItems();
    for (std::size_t index = 0; index < m_controls->records.size(); ++index)
    {
        const LinkRecord& record = m_controls->records[index];
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = static_cast<int>(index);
        item.pszText = const_cast<wchar_t*>(record.linkPath.c_str());
        item.lParam = static_cast<LPARAM>(index);
        const int row = m_controls->history.InsertItem(&item);
        m_controls->history.SetItemText(row, 1, record.targetPath.c_str());
        m_controls->history.SetItemText(row, 2, record.type == LinkType::Directory ? L"目录" : L"文件");
        m_controls->history.SetItemText(row, 3, record.createdAt.c_str());
        m_controls->history.SetItemText(row, 4, GetRecordStatus(record));
    }
}

void AppController::CreateLink(bool moveData)
{
    const std::wstring source = m_controls->sourceEdit.GetTextW();
    const std::wstring target = m_controls->targetEdit.GetTextW();
    LinkOperationResult result = moveData
        ? LinkService::MoveDataAndCreateLink(source, target)
        : LinkService::CreateLink(source, target);
    if (!result.success)
    {
        SetStatus(result.message);
        MessageBoxW(m_window, result.message.c_str(), L"文件链接", MB_ICONWARNING | MB_OK);
        return;
    }

    const std::wstring normalizedLink = LinkService::NormalizePath(source);
    const std::wstring normalizedTarget = LinkService::NormalizePath(target);
    const auto existing = std::find_if(m_controls->records.begin(), m_controls->records.end(),
        [&normalizedLink](const LinkRecord& record) {
            const std::wstring existingLink = LinkService::NormalizePath(record.linkPath);
            return CompareStringOrdinal(existingLink.c_str(), -1, normalizedLink.c_str(), -1, TRUE) == CSTR_EQUAL;
        });
    const bool historyUpdated = existing != m_controls->records.end();
    if (historyUpdated)
    {
        // 同一 A 路径只保留一条历史记录；重复创建时不改动原目标和类型，只刷新时间。
        existing->createdAt = CurrentTimestamp();
    }
    else
    {
        LinkRecord record;
        record.linkPath = normalizedLink;
        record.targetPath = normalizedTarget;
        record.type = result.type;
        record.createdAt = CurrentTimestamp();
        m_controls->records.push_back(std::move(record));
    }
    std::wstring saveError;
    if (!m_controls->storage.Save(m_controls->records, m_controls->settings, saveError))
    {
        SetStatus(L"链接已创建，但保存历史失败：" + saveError);
        MessageBoxW(m_window, saveError.c_str(), L"文件链接", MB_ICONWARNING | MB_OK);
    }
    else
    {
        SetStatus(historyUpdated
            ? result.message + L" 历史记录已存在，仅更新时间。"
            : result.message + L" 已写入历史记录。");
    }
    RefreshHistoryList();
    RefreshTree();
}

void AppController::CheckSourcePathUsage()
{
    const std::wstring source = m_controls->sourceEdit.GetTextW();
    const PathUsageCheckResult result = LinkService::CheckPathUsage(source);
    SetStatus(result.message);
    const UINT icon = result.success && !result.inUse ? MB_ICONINFORMATION : MB_ICONWARNING;
    MessageBoxW(m_window, result.message.c_str(), L"检查文件占用", icon | MB_OK);
}

void AppController::ScheduleSettingsSave()
{
    if (!m_controls || m_controls->restoringSettings)
    {
        return;
    }
    // 先同步内存中的设置，让随后立即执行的创建链接或删除记录也带上最新路径。
    m_controls->settings.sourcePath = m_controls->sourceEdit.GetTextW();
    m_controls->settings.targetPath = m_controls->targetEdit.GetTextW();
    // 编辑框可能连续产生多个 EN_CHANGE，定时器只保留最后一次写盘请求。
    SetTimer(m_window, SettingsSaveTimer, SettingsSaveDelayMs, nullptr);
}

bool AppController::SaveCurrentSettings(bool reportError)
{
    if (!m_controls)
    {
        return false;
    }

    m_controls->settings.sourcePath = m_controls->sourceEdit.GetTextW();
    m_controls->settings.targetPath = m_controls->targetEdit.GetTextW();
    std::wstring error;
    if (m_controls->storage.Save(m_controls->records, m_controls->settings, error))
    {
        return true;
    }

    SetStatus(L"保存路径配置失败：" + error);
    if (reportError)
    {
        MessageBoxW(m_window, error.c_str(), L"文件链接", MB_ICONWARNING | MB_OK);
    }
    return false;
}

void AppController::RestoreSettings()
{
    if (!m_controls)
    {
        return;
    }

    // SetWindowTextW 会发送 EN_CHANGE，恢复期间禁止把尚未完成的恢复值再次写回磁盘。
    m_controls->restoringSettings = true;
    m_controls->sourceEdit.SetWindowTextW(m_controls->settings.sourcePath.c_str());
    m_controls->targetEdit.SetWindowTextW(m_controls->settings.targetPath.c_str());
    m_controls->restoringSettings = false;

    const bool sourceExists = !m_controls->settings.sourcePath.empty() &&
        GetFileAttributesW(m_controls->settings.sourcePath.c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool targetExists = !m_controls->settings.targetPath.empty() &&
        GetFileAttributesW(m_controls->settings.targetPath.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (sourceExists || targetExists)
    {
        RefreshTree();
    }
}

void AppController::ShowTreeContextMenu(bool sourceTree, void* notification)
{
    const auto* mouse = static_cast<const NMTLVMOUSE*>(notification);
    if (!mouse || mouse->hit.item.lParam <= 0 || (mouse->hit.flags & TLVHT_NOWHERE) != 0)
    {
        return;
    }

    kuodafu::TreeListViewCtrl& tree = sourceTree ? m_controls->sourceTree : m_controls->targetTree;
    FileTreeModel& model = sourceTree ? m_controls->sourceTreeModel : m_controls->targetTreeModel;
    const std::size_t nodeIndex = static_cast<std::size_t>(mouse->hit.item.lParam - 1);
    if (!model.GetNode(nodeIndex))
    {
        return;
    }
    tree.SelectItem(&mouse->hit.item);

    HMENU menu = CreatePopupMenu();
    if (!menu)
    {
        SetStatus(L"无法创建树节点菜单。");
        return;
    }
    AppendMenuW(menu, MF_STRING, IdLocateTreePath, L"定位目录");

    POINT screenPoint = mouse->pt;
    if (!ClientToScreen(tree.GetWindow(), &screenPoint))
    {
        DestroyMenu(menu);
        SetStatus(L"无法获取树节点菜单位置。");
        return;
    }
    const int command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
        screenPoint.x, screenPoint.y, 0, m_window, nullptr);
    DestroyMenu(menu);
    if (command == IdLocateTreePath)
    {
        LocateTreePath(sourceTree, nodeIndex);
    }
}

void AppController::LocateTreePath(bool sourceTree, std::size_t nodeIndex)
{
    FileTreeModel& model = sourceTree ? m_controls->sourceTreeModel : m_controls->targetTreeModel;
    const FileTreeNode* node = model.GetNode(nodeIndex);
    if (!node || GetFileAttributesW(node->fullPath.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        SetStatus(L"所选路径不存在，无法定位。");
        return;
    }
    if (!locatfile(node->fullPath.c_str()))
    {
        SetStatus(L"无法在资源管理器中定位所选路径。");
        return;
    }
    SetStatus(L"已在资源管理器中定位所选路径。");
}

void AppController::DeleteSelectedHistoryRecord()
{
    const int selected = m_controls->history.GetIndex();
    if (selected < 0)
    {
        SetStatus(L"请先选择要删除的历史记录。删除记录不会删除文件系统链接。");
        return;
    }
    LVITEMW item{};
    item.mask = LVIF_PARAM;
    item.iItem = selected;
    if (!m_controls->history.GetItem(&item) || static_cast<std::size_t>(item.lParam) >= m_controls->records.size())
    {
        SetStatus(L"无法读取选中的历史记录。");
        return;
    }
    m_controls->records.erase(m_controls->records.begin() + item.lParam);
    std::wstring error;
    if (!m_controls->storage.Save(m_controls->records, m_controls->settings, error))
    {
        SetStatus(L"删除记录后保存历史失败：" + error);
    }
    else
    {
        SetStatus(L"历史记录已删除，文件系统链接未受影响。");
    }
    RefreshHistoryList();
}

void AppController::OpenSelectedHistoryPath()
{
    const int selected = m_controls->history.GetIndex();
    if (selected < 0)
    {
        SetStatus(L"请先选择一条历史记录。");
        return;
    }
    LVITEMW item{};
    item.mask = LVIF_PARAM;
    item.iItem = selected;
    if (!m_controls->history.GetItem(&item) || static_cast<std::size_t>(item.lParam) >= m_controls->records.size())
    {
        SetStatus(L"无法读取选中的历史记录。");
        return;
    }
    const LinkRecord& record = m_controls->records[static_cast<std::size_t>(item.lParam)];
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(m_window, L"open", record.linkPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
    {
        SetStatus(L"无法打开链接路径。");
    }
}

void AppController::ShowPage(int page)
{
    const bool treeVisible = page == 0;
    m_controls->sourceTreeLabel.SetVisible(treeVisible);
    m_controls->sourceTree.SetVisible(treeVisible);
    m_controls->targetTreeLabel.SetVisible(treeVisible);
    m_controls->targetTree.SetVisible(treeVisible);
    m_controls->history.SetVisible(!treeVisible);
    m_controls->openHistoryButton.SetVisible(!treeVisible);
    m_controls->deleteHistoryButton.SetVisible(!treeVisible);
}

void AppController::SetStatus(const std::wstring& text)
{
    if (m_controls && m_controls->status.IsWindow())
    {
        m_controls->status.SetWindowTextW(text.c_str());
    }
}

std::wstring AppController::CurrentTimestamp()
{
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t value[32]{};
    swprintf_s(value, L"%04u-%02u-%02u %02u:%02u:%02u", time.wYear, time.wMonth, time.wDay,
        time.wHour, time.wMinute, time.wSecond);
    return value;
}
}
