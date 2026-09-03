#pragma once

#include <control/CEdit.h>

#include <windows.h>

#include <cstddef>
#include <string>

namespace file_link
{
/**
 * @brief 管理主窗口、控件布局和用户命令的 UI 控制器。
 */
class AppController
{
public:
    /**
     * @brief 创建与主窗口关联的控制器。
     * @param window 主窗口句柄。
     * @param instance 应用程序实例句柄。
     * @return 构造函数无返回值。
     */
    AppController(HWND window, HINSTANCE instance);

    /**
     * @brief 释放控件关联的模型和历史数据。
     * @return 析构函数无返回值。
     */
    ~AppController();

    /**
     * @brief 初始化所有子控件、列和本地历史数据。
     * @return 所有必要控件创建成功时返回 true。
     */
    bool Initialize();

    /**
     * @brief 分发主窗口接收的消息。
     * @param message Win32 消息编号。
     * @param wParam 消息 WPARAM。
     * @param lParam 消息 LPARAM。
     * @return 已处理消息返回对应结果，未处理消息转发给默认窗口过程。
     */
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

private:
    struct Controls;

    /** @brief 根据客户区重新布置所有控件。 */
    void Layout();

    /**
     * @brief 执行一个按钮或菜单命令。
     * @param command 控件或菜单命令 ID。
     */
    void ExecuteCommand(WORD command);

    /**
     * @brief 打开文件选择器并将结果写回指定编辑框。
     * @param edit 接收完整文件路径的编辑框。
     * @param title 对话框标题。
     */
    void PickFile(kuodafu::CEdit& edit, const wchar_t* title);

    /**
     * @brief 打开目录选择器并将结果写回指定编辑框。
     * @param edit 接收完整目录路径的编辑框。
     * @param title 对话框标题。
     */
    void PickFolder(kuodafu::CEdit& edit, const wchar_t* title);

    /** @brief 从 A、B 两个路径编辑框读取文件或目录并刷新上下两个树形列表。 */
    void RefreshTree();

    /**
     * @brief 从指定路径刷新 A 或 B 的单个树表。
     * @param sourceTree 为 true 时刷新 A 路径树表，否则刷新 B 路径树表。
     * @param path 要加载的文件或目录路径。
     * @param error 接收加载失败或部分目录无法读取的说明。
     * @return 成功读取根节点时返回 true。
     */
    bool RefreshTreePane(bool sourceTree, const std::wstring& path, std::wstring& error);

    /**
     * @brief 重建指定路径树表的层级，单元格内容始终从对应模型事件提供。
     * @param sourceTree 为 true 时操作 A 路径树表，否则操作 B 路径树表。
     */
    void PopulateTree(bool sourceTree);

    /**
     * @brief 递归插入一个模型节点。
     * @param sourceTree 为 true 时操作 A 路径树表，否则操作 B 路径树表。
     * @param index 模型节点索引。
     * @param parent 目标树的父项目，根节点传 nullptr。
     * @return 插入成功时返回控件项目句柄。
     */
    void* InsertTreeNode(bool sourceTree, std::size_t index, void* parent);

    /**
     * @brief 响应树列表的显示信息请求。
     * @param sourceTree 为 true 时来自 A 路径树表，否则来自 B 路径树表。
     * @param notification 指向 NMTLVGETDISPINFO 的通知数据。
     */
    void ProvideTreeDisplayInfo(bool sourceTree, void* notification);

    /** @brief 将内存中的历史记录同步到列表视图。 */
    void RefreshHistoryList();

    /**
     * @brief 创建链接并在成功后持久化记录。
     * @param moveData 为 true 时先移动现有数据。
     */
    void CreateLink(bool moveData);

    /** @brief 检查 A 路径是否存在会阻止移动的文件占用，并展示检查结果。 */
    void CheckSourcePathUsage();

    /**
     * @brief 安排一次合并后的路径设置保存。
     *
     * 编辑框连续输入时通过短定时器合并写入，避免每个字符都触发磁盘操作。
     */
    void ScheduleSettingsSave();

    /**
     * @brief 将当前编辑框路径保存到配置文件。
     * @param reportError 保存失败时是否弹出提示框。
     * @return 配置保存成功时返回 true。
     */
    bool SaveCurrentSettings(bool reportError);

    /**
     * @brief 用已读取的设置恢复编辑框内容并尝试加载目录树。
     */
    void RestoreSettings();

    /**
     * @brief 显示树节点的右键菜单。
     * @param sourceTree 为 true 时来自 A 路径树表，否则来自 B 路径树表。
     * @param notification 指向 NMTLVMOUSE 通知数据。
     */
    void ShowTreeContextMenu(bool sourceTree, void* notification);

    /**
     * @brief 在资源管理器中定位指定树节点的路径。
     * @param sourceTree 为 true 时定位 A 路径树表节点，否则定位 B 路径树表节点。
     * @param nodeIndex 文件树模型节点索引。
     */
    void LocateTreePath(bool sourceTree, std::size_t nodeIndex);

    /** @brief 从历史列表删除选中记录，不会删除文件系统中的链接。 */
    void DeleteSelectedHistoryRecord();

    /** @brief 用资源管理器打开选中历史记录的链接路径。 */
    void OpenSelectedHistoryPath();

    /**
     * @brief 切换标签页显示的子控件。
     * @param page 目标标签页索引。
     */
    void ShowPage(int page);

    /**
     * @brief 更新底部状态文本。
     * @param text 新状态文本。
     */
    void SetStatus(const std::wstring& text);

    /**
     * @brief 生成当前本地时间用于历史记录。
     * @return 格式为 yyyy-MM-dd HH:mm:ss 的时间文本。
     */
    static std::wstring CurrentTimestamp();

    HWND m_window{};
    HINSTANCE m_instance{};
    Controls* m_controls{};
};
}
