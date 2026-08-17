#include "AppController.h"

#include "FileTreeModel.h"
#include "LinkService.h"
#include "LinkStorage.h"
#include "LinkTypes.h"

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
    IdSourceEdit = 1001,
    IdTargetEdit,
    IdSourceFile,
    IdSourceFolder,
    IdTargetFile,
    IdTargetFolder,
    IdCreateLink,
    IdMoveAndLink,
    IdCheckUsage,
    IdRefreshTree,
    IdTab,
    IdTree,
    IdHistoryList,
    IdDeleteHistory,
    IdOpenHistory,
    IdLocateTreePath,
    IdStatus,
};

constexpr UINT_PTR SettingsSaveTimer = 1;
constexpr UINT SettingsSaveDelayMs = 400;

/**
 * @brief 创建具有统一字体的子窗口控件。
 * @param className Win32 窗口类。
 * @param text 初始文本。
 * @param style 窗口样式。
 * @param id 控件 ID。
 * @param parent 父窗口。
 * @param instance 应用实例。
 * @return 创建成功时返回窗口句柄。
 */
HWND CreateControl(const wchar_t* className, const wchar_t* text, DWORD style, int id, HWND parent, HINSTANCE instance)
{
    HWND control = CreateWindowExW(0, className, text, style, 0, 0, 0, 0, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
    if (control)
    {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    }
    return control;
}

/**
 * @brief 添加一个标准列表视图列。
 * @param list 列表视图句柄。
 * @param index 列索引。
 * @param title 列标题。
 * @param width 初始像素宽度。
 */
void AddListColumn(HWND list, int index, const wchar_t* title, int width)
{
    LVCOLUMNW column{};
    column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    column.pszText = const_cast<wchar_t*>(title);
    column.cx = width;
    column.iSubItem = index;
    ListView_InsertColumn(list, index, &column);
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
    HWND sourceLabel{};
    HWND sourceEdit{};
    HWND targetLabel{};
    HWND targetEdit{};
    HWND tab{};
    HWND history{};
    HWND status{};
    kuodafu::TreeListViewCtrl tree;
    FileTreeModel treeModel;
    LinkStorage storage;
    std::vector<LinkRecord> records;
    LinkSettings settings;
    std::wstring previewPath;
    std::wstring displayText;
    bool restoringSettings{};
};

AppController::AppController(HWND window, HINSTANCE instance) : m_window(window), m_instance(instance)
{
}

AppController::~AppController()
{
    if (m_controls)
    {
        // 子窗口在 WM_NCDESTROY 前已销毁，先解绑句柄以避免基础封装访问失效窗口。
        m_controls->tree.Detach();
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

    m_controls->sourceLabel = CreateControl(L"STATIC", L"链接路径（A，程序继续读取的位置）", WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0, m_window, m_instance);
    m_controls->sourceEdit = CreateControl(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL,
        IdSourceEdit, m_window, m_instance);
    CreateControl(L"BUTTON", L"文件...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, IdSourceFile, m_window, m_instance);
    CreateControl(L"BUTTON", L"目录...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, IdSourceFolder, m_window, m_instance);

    m_controls->targetLabel = CreateControl(L"STATIC", L"实际存储路径（B，数据所在的位置）", WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, 0, m_window, m_instance);
    m_controls->targetEdit = CreateControl(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL,
        IdTargetEdit, m_window, m_instance);
    CreateControl(L"BUTTON", L"文件...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, IdTargetFile, m_window, m_instance);
    CreateControl(L"BUTTON", L"目录...", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, IdTargetFolder, m_window, m_instance);

    CreateControl(L"BUTTON", L"创建链接", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, IdCreateLink, m_window, m_instance);
    CreateControl(L"BUTTON", L"移动数据并创建链接", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, IdMoveAndLink, m_window, m_instance);
    CreateControl(L"BUTTON", L"检查文件占用", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, IdCheckUsage, m_window, m_instance);
    CreateControl(L"BUTTON", L"刷新目录", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, IdRefreshTree, m_window, m_instance);

    m_controls->tab = CreateControl(WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, IdTab, m_window, m_instance);
    TCITEMW page{};
    page.mask = TCIF_TEXT;
    page.pszText = const_cast<wchar_t*>(L"目录内容");
    TabCtrl_InsertItem(m_controls->tab, 0, &page);
    page.pszText = const_cast<wchar_t*>(L"历史链接");
    TabCtrl_InsertItem(m_controls->tab, 1, &page);

    HWND treeWindow = CreateWindowExW(WS_EX_CLIENTEDGE, TREELISTVIEW_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | TLVS_HASLINES | TLVS_HASBUTTONS | TLVS_FULLROWSELECT | TLVS_TRACKSELECT,
        0, 0, 0, 0, m_window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IdTree)), m_instance, nullptr);
    if (!treeWindow)
    {
        return false;
    }
    m_controls->tree.Attach(treeWindow);
    m_controls->tree.SetExtendedStyle(TLVS_EX_GRIDLINES | TLVS_EX_DOUBLEBUFFER | TLVS_EX_HEADER, TLVS_EX_GRIDLINES | TLVS_EX_DOUBLEBUFFER | TLVS_EX_HEADER);
    m_controls->tree.InsertColumn(0, 220, TLVCFMT_LEFT, 0, 80, 0, L"文件名");
    m_controls->tree.InsertColumn(1, 380, TLVCFMT_LEFT, 0, 80, 0, L"路径");
    m_controls->tree.InsertColumn(2, 110, TLVCFMT_RIGHT, 0, 60, 0, L"大小");
    m_controls->tree.InsertColumn(3, 155, TLVCFMT_LEFT, 0, 120, 0, L"修改时间");

    m_controls->history = CreateControl(WC_LISTVIEWW, L"", WS_CHILD | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        IdHistoryList, m_window, m_instance);
    ListView_SetExtendedListViewStyle(m_controls->history, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    AddListColumn(m_controls->history, 0, L"链接路径", 260);
    AddListColumn(m_controls->history, 1, L"实际存储路径", 260);
    AddListColumn(m_controls->history, 2, L"类型", 75);
    AddListColumn(m_controls->history, 3, L"创建时间", 145);
    AddListColumn(m_controls->history, 4, L"状态", 85);
    CreateControl(L"BUTTON", L"打开路径", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, IdOpenHistory, m_window, m_instance);
    CreateControl(L"BUTTON", L"删除记录", WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, IdDeleteHistory, m_window, m_instance);

    m_controls->status = CreateControl(L"STATIC", L"就绪。选择 A、B 路径后可以创建链接或迁移数据。", WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP,
        IdStatus, m_window, m_instance);

    std::wstring storageError;
    if (!m_controls->storage.Load(m_controls->records, m_controls->settings, storageError))
    {
        SetStatus(storageError);
    }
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
            ShowPage(TabCtrl_GetCurSel(m_controls->tab));
            return 0;
        }
        if (header && header->idFrom == IdTree && header->code == TLVN_GETDISPINFO)
        {
            ProvideTreeDisplayInfo(reinterpret_cast<void*>(lParam));
            return 0;
        }
        if (header && header->idFrom == IdTree && header->code == TLVN_RCLICK)
        {
            ShowTreeContextMenu(reinterpret_cast<void*>(lParam));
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
    MoveWindow(m_controls->sourceLabel, margin, y, labelWidth - 8, rowHeight, TRUE);
    MoveWindow(m_controls->sourceEdit, inputX, y, editWidth, rowHeight, TRUE);
    MoveWindow(GetDlgItem(m_window, IdSourceFile), fileButtonX, y, buttonWidth, rowHeight, TRUE);
    MoveWindow(GetDlgItem(m_window, IdSourceFolder), folderButtonX, y, buttonWidth, rowHeight, TRUE);
    y += rowHeight + 8;
    MoveWindow(m_controls->targetLabel, margin, y, labelWidth - 8, rowHeight, TRUE);
    MoveWindow(m_controls->targetEdit, inputX, y, editWidth, rowHeight, TRUE);
    MoveWindow(GetDlgItem(m_window, IdTargetFile), fileButtonX, y, buttonWidth, rowHeight, TRUE);
    MoveWindow(GetDlgItem(m_window, IdTargetFolder), folderButtonX, y, buttonWidth, rowHeight, TRUE);
    y += rowHeight + 10;
    MoveWindow(GetDlgItem(m_window, IdCreateLink), inputX, y, 108, rowHeight, TRUE);
    MoveWindow(GetDlgItem(m_window, IdMoveAndLink), inputX + 116, y, 160, rowHeight, TRUE);
    MoveWindow(GetDlgItem(m_window, IdCheckUsage), inputX + 284, y, 116, rowHeight, TRUE);
    MoveWindow(GetDlgItem(m_window, IdRefreshTree), inputX + 408, y, 98, rowHeight, TRUE);
    y += rowHeight + 12;

    const int statusHeight = 25;
    const int tabHeight = (std::max)(160, height - y - statusHeight - margin);
    MoveWindow(m_controls->tab, margin, y, width - margin * 2, tabHeight, TRUE);
    RECT page{};
    GetClientRect(m_controls->tab, &page);
    TabCtrl_AdjustRect(m_controls->tab, FALSE, &page);
    MapWindowPoints(m_controls->tab, m_window, reinterpret_cast<POINT*>(&page), 2);
    const int actionHeight = rowHeight + 8;
    MoveWindow(m_controls->tree.GetWindow(), page.left, page.top, page.right - page.left, page.bottom - page.top, TRUE);
    MoveWindow(m_controls->history, page.left, page.top, page.right - page.left,
        (std::max)(40, static_cast<int>(page.bottom - page.top) - actionHeight), TRUE);
    MoveWindow(GetDlgItem(m_window, IdOpenHistory), page.left, page.bottom - rowHeight, 98, rowHeight, TRUE);
    MoveWindow(GetDlgItem(m_window, IdDeleteHistory), page.left + 106, page.bottom - rowHeight, 98, rowHeight, TRUE);
    MoveWindow(m_controls->status, margin, height - statusHeight, width - margin * 2, statusHeight, TRUE);
}

void AppController::ExecuteCommand(WORD command)
{
    switch (command)
    {
    case IdSourceFile:
        PickFile(m_controls->sourceEdit, L"选择链接路径中的文件", true);
        break;
    case IdSourceFolder:
        PickFolder(m_controls->sourceEdit, L"选择链接路径中的目录", true);
        break;
    case IdTargetFile:
        PickFile(m_controls->targetEdit, L"选择实际存储文件", true);
        break;
    case IdTargetFolder:
        PickFolder(m_controls->targetEdit, L"选择实际存储目录", true);
        break;
    case IdCreateLink:
        CreateLink(false);
        break;
    case IdMoveAndLink:
        CreateLink(true);
        break;
    case IdCheckUsage:
        CheckSourcePathUsage();
        break;
    case IdRefreshTree:
        RefreshTree();
        break;
    case IdDeleteHistory:
        DeleteSelectedHistoryRecord();
        break;
    case IdOpenHistory:
        OpenSelectedHistoryPath();
        break;
    default:
        break;
    }
}

void AppController::PickFile(HWND edit, const wchar_t* title, bool previewSelection)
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
        SetWindowTextW(edit, selected.c_str());
        ScheduleSettingsSave();
        if (previewSelection)
        {
            m_controls->previewPath = selected;
            RefreshTree();
        }
    }
}

void AppController::PickFolder(HWND edit, const wchar_t* title, bool previewSelection)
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
        SetWindowTextW(edit, selected.c_str());
        ScheduleSettingsSave();
        if (previewSelection)
        {
            m_controls->previewPath = selected;
            RefreshTree();
        }
    }
}

void AppController::RefreshTree()
{
    std::wstring path = m_controls->previewPath;
    if (path.empty())
    {
        path = GetWindowText(m_controls->sourceEdit);
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            path = GetWindowText(m_controls->targetEdit);
        }
    }
    std::wstring error;
    if (!m_controls->treeModel.Load(path, error))
    {
        m_controls->tree.DeleteAllItems();
        SetStatus(error);
        return;
    }
    PopulateTree();
    SetStatus(error.empty() ? L"目录内容已刷新。" : L"目录内容已刷新，但有部分路径无法读取：" + error);
}

void AppController::PopulateTree()
{
    m_controls->tree.DeleteAllItems();
    const std::size_t root = m_controls->treeModel.RootIndex();
    if (root != static_cast<std::size_t>(-1))
    {
        InsertTreeNode(root, nullptr);
    }
}

void* AppController::InsertTreeNode(std::size_t index, void* parent)
{
    const FileTreeNode* node = m_controls->treeModel.GetNode(index);
    if (!node)
    {
        return nullptr;
    }
    // 控件只保存稳定索引与父子关系；所有文本由 TLVN_GETDISPINFO 从模型按需读取。
    const UINT state = node->isDirectory ? TLVIS_EXPANDED : 0;
    HTLVITEM item = m_controls->tree.InsertItem(reinterpret_cast<HTLVITEM>(parent), static_cast<LPARAM>(index + 1),
        state, 0xFFFFFFFFU, 0, node->children.empty() ? 0 : 1);
    if (!item)
    {
        return nullptr;
    }
    for (const std::size_t child : node->children)
    {
        InsertTreeNode(child, item);
    }
    return item;
}

void AppController::ProvideTreeDisplayInfo(void* notification)
{
    auto* info = static_cast<NMTLVGETDISPINFO*>(notification);
    if (!info || (info->requestMask & TLVDIF_TEXT) == 0 || info->item.isVirtualSubItem || info->item.lParam == 0)
    {
        return;
    }
    const std::size_t index = static_cast<std::size_t>(info->item.lParam - 1);
    m_controls->displayText = m_controls->treeModel.GetCellText(index, info->iSubItem);
    info->pszText = m_controls->displayText.c_str();
    info->cchText = static_cast<int>(m_controls->displayText.size());
    info->mask |= TLVDIF_TEXT;
}

void AppController::RefreshHistoryList()
{
    ListView_DeleteAllItems(m_controls->history);
    for (std::size_t index = 0; index < m_controls->records.size(); ++index)
    {
        const LinkRecord& record = m_controls->records[index];
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = static_cast<int>(index);
        item.pszText = const_cast<wchar_t*>(record.linkPath.c_str());
        item.lParam = static_cast<LPARAM>(index);
        const int row = ListView_InsertItem(m_controls->history, &item);
        ListView_SetItemText(m_controls->history, row, 1, const_cast<wchar_t*>(record.targetPath.c_str()));
        ListView_SetItemText(m_controls->history, row, 2, const_cast<wchar_t*>(record.type == LinkType::Directory ? L"目录" : L"文件"));
        ListView_SetItemText(m_controls->history, row, 3, const_cast<wchar_t*>(record.createdAt.c_str()));
        ListView_SetItemText(m_controls->history, row, 4, const_cast<wchar_t*>(GetRecordStatus(record)));
    }
}

void AppController::CreateLink(bool moveData)
{
    const std::wstring source = GetWindowText(m_controls->sourceEdit);
    const std::wstring target = GetWindowText(m_controls->targetEdit);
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
    m_controls->previewPath = LinkService::NormalizePath(target);
    RefreshTree();
}

void AppController::CheckSourcePathUsage()
{
    const std::wstring source = GetWindowText(m_controls->sourceEdit);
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
    m_controls->settings.sourcePath = GetWindowText(m_controls->sourceEdit);
    m_controls->settings.targetPath = GetWindowText(m_controls->targetEdit);
    // 编辑框可能连续产生多个 EN_CHANGE，定时器只保留最后一次写盘请求。
    SetTimer(m_window, SettingsSaveTimer, SettingsSaveDelayMs, nullptr);
}

bool AppController::SaveCurrentSettings(bool reportError)
{
    if (!m_controls)
    {
        return false;
    }

    m_controls->settings.sourcePath = GetWindowText(m_controls->sourceEdit);
    m_controls->settings.targetPath = GetWindowText(m_controls->targetEdit);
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
    SetWindowTextW(m_controls->sourceEdit, m_controls->settings.sourcePath.c_str());
    SetWindowTextW(m_controls->targetEdit, m_controls->settings.targetPath.c_str());
    m_controls->restoringSettings = false;

    const auto pathExists = [](const std::wstring& path) {
        return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    };
    if (pathExists(m_controls->settings.sourcePath))
    {
        m_controls->previewPath = m_controls->settings.sourcePath;
    }
    else if (pathExists(m_controls->settings.targetPath))
    {
        m_controls->previewPath = m_controls->settings.targetPath;
    }
    if (!m_controls->previewPath.empty())
    {
        RefreshTree();
    }
}

void AppController::ShowTreeContextMenu(void* notification)
{
    const auto* mouse = static_cast<const NMTLVMOUSE*>(notification);
    if (!mouse || mouse->hit.item.lParam <= 0 || (mouse->hit.flags & TLVHT_NOWHERE) != 0)
    {
        return;
    }

    const std::size_t nodeIndex = static_cast<std::size_t>(mouse->hit.item.lParam - 1);
    if (!m_controls->treeModel.GetNode(nodeIndex))
    {
        return;
    }
    m_controls->tree.SelectItem(&mouse->hit.item);

    HMENU menu = CreatePopupMenu();
    if (!menu)
    {
        SetStatus(L"无法创建树节点菜单。");
        return;
    }
    AppendMenuW(menu, MF_STRING, IdLocateTreePath, L"定位目录");

    POINT screenPoint = mouse->pt;
    if (!ClientToScreen(m_controls->tree.GetWindow(), &screenPoint))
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
        LocateTreePath(nodeIndex);
    }
}

void AppController::LocateTreePath(std::size_t nodeIndex)
{
    const FileTreeNode* node = m_controls->treeModel.GetNode(nodeIndex);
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
    const int selected = ListView_GetNextItem(m_controls->history, -1, LVNI_SELECTED);
    if (selected < 0)
    {
        SetStatus(L"请先选择要删除的历史记录。删除记录不会删除文件系统链接。");
        return;
    }
    LVITEMW item{};
    item.mask = LVIF_PARAM;
    item.iItem = selected;
    if (!ListView_GetItem(m_controls->history, &item) || static_cast<std::size_t>(item.lParam) >= m_controls->records.size())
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
    const int selected = ListView_GetNextItem(m_controls->history, -1, LVNI_SELECTED);
    if (selected < 0)
    {
        SetStatus(L"请先选择一条历史记录。");
        return;
    }
    LVITEMW item{};
    item.mask = LVIF_PARAM;
    item.iItem = selected;
    if (!ListView_GetItem(m_controls->history, &item) || static_cast<std::size_t>(item.lParam) >= m_controls->records.size())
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
    ShowWindow(m_controls->tree.GetWindow(), treeVisible ? SW_SHOW : SW_HIDE);
    ShowWindow(m_controls->history, treeVisible ? SW_HIDE : SW_SHOW);
    ShowWindow(GetDlgItem(m_window, IdOpenHistory), treeVisible ? SW_HIDE : SW_SHOW);
    ShowWindow(GetDlgItem(m_window, IdDeleteHistory), treeVisible ? SW_HIDE : SW_SHOW);
}

void AppController::SetStatus(const std::wstring& text)
{
    if (m_controls && m_controls->status)
    {
        SetWindowTextW(m_controls->status, text.c_str());
    }
}

std::wstring AppController::GetWindowText(HWND edit)
{
    const int length = GetWindowTextLengthW(edit);
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    if (length > 0)
    {
        ::GetWindowTextW(edit, text.data(), length + 1);
    }
    text.resize(static_cast<std::size_t>(length));
    return text;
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
