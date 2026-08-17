#pragma once

#include <windows.h>

#include <cstddef>
#include <string>
#include <vector>

namespace file_link
{
/**
 * @brief 目录树中一个文件或目录的不可变展示数据。
 */
struct FileTreeNode
{
    std::wstring name;
    std::wstring fullPath;
    bool isDirectory{};
    unsigned long long size{};
    FILETIME lastWriteTime{};
    std::vector<std::size_t> children;
};

/**
 * @brief 将文件系统快照保存为树列表控件的外部虚拟数据源。
 */
class FileTreeModel
{
public:
    /**
     * @brief 递归读取路径并构建树快照。
     * @param rootPath 要读取的文件或目录。
     * @param error 接收失败或部分读取受限提示。
     * @return 至少成功读取根节点时返回 true。
     */
    bool Load(const std::wstring& rootPath, std::wstring& error);

    /**
     * @brief 清除当前快照。
     * @return 无返回值。
     */
    void Clear();

    /**
     * @brief 获取根节点索引。
     * @return 快照为空时返回 npos。
     */
    std::size_t RootIndex() const;

    /**
     * @brief 获取指定节点数据。
     * @param index 节点索引。
     * @return 索引有效时返回节点指针，否则返回 nullptr。
     */
    const FileTreeNode* GetNode(std::size_t index) const;

    /**
     * @brief 生成树列表某个单元格的显示文本。
     * @param index 节点索引。
     * @param column 列索引，依次为名称、路径、大小、修改时间。
     * @return 可直接提供给 TLVN_GETDISPINFO 的文本。
     */
    std::wstring GetCellText(std::size_t index, int column) const;

private:
    /**
     * @brief 读取一个路径及其所有直接子项。
     * @param path 当前要读取的路径。
     * @param error 接收首个读取失败说明。
     * @return 新建节点的稳定索引；失败时返回 npos。
     */
    std::size_t AddPath(const std::wstring& path, std::wstring& error);

    /**
     * @brief 格式化字节数。
     * @param bytes 字节数。
     * @return 人类可读的容量文本。
     */
    static std::wstring FormatSize(unsigned long long bytes);

    /**
     * @brief 格式化 Windows FILETIME。
     * @param value 要格式化的时间。
     * @return 本地日期和时间文本，时间不可用时返回短横线。
     */
    static std::wstring FormatTime(const FILETIME& value);

    std::vector<FileTreeNode> m_nodes;
    std::size_t m_rootIndex{ static_cast<std::size_t>(-1) };
};
}
