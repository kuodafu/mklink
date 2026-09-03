#include "FileTreeModel.h"

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <system_error>

namespace file_link
{
namespace
{
constexpr std::size_t kInvalidIndex = static_cast<std::size_t>(-1);

/**
 * @brief 使用 Win32 属性 API 读取路径元数据，避免 std::filesystem 时间时钟转换差异。
 * @param path 要读取的路径。
 * @param data 接收属性数据。
 * @return 读取成功时返回 true。
 */
bool ReadAttributes(const std::wstring& path, WIN32_FILE_ATTRIBUTE_DATA& data)
{
    return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) != FALSE;
}

/**
 * @brief 以目录优先、名称不区分大小写的顺序排列扫描项。
 * @param left 左侧目录项。
 * @param right 右侧目录项。
 * @return left 应排在 right 前时返回 true。
 */
bool EntryLess(const std::filesystem::directory_entry& left, const std::filesystem::directory_entry& right)
{
    std::error_code leftError;
    std::error_code rightError;
    const bool leftDirectory = left.is_directory(leftError) && !leftError;
    const bool rightDirectory = right.is_directory(rightError) && !rightError;
    if (leftDirectory != rightDirectory)
    {
        return leftDirectory;
    }
    return CompareStringOrdinal(left.path().filename().c_str(), -1, right.path().filename().c_str(), -1, TRUE) == CSTR_LESS_THAN;
}
}

bool FileTreeModel::Load(const std::wstring& rootPath, std::wstring& error)
{
    Clear();
    error.clear();
    if (rootPath.empty())
    {
        error = L"请选择要预览的文件或目录。";
        return false;
    }

    m_rootIndex = AddPath(rootPath, error);
    if (m_rootIndex == kInvalidIndex)
    {
        Clear();
        if (error.empty())
        {
            error = L"无法读取所选路径。";
        }
        return false;
    }
    return true;
}

void FileTreeModel::Clear()
{
    m_nodes.clear();
    m_rootIndex = kInvalidIndex;
}

std::size_t FileTreeModel::RootIndex() const
{
    return m_rootIndex;
}

const FileTreeNode* FileTreeModel::GetNode(std::size_t index) const
{
    return index < m_nodes.size() ? &m_nodes[index] : nullptr;
}

std::wstring FileTreeModel::GetCellText(std::size_t index, int column) const
{
    const FileTreeNode* node = GetNode(index);
    if (!node)
    {
        return {};
    }
    switch (column)
    {
    case 0:
        return node->name;
    case 1:
        return node->fullPath;
    case 2:
        return FormatSize(node->size);
    case 3:
        return FormatTime(node->lastWriteTime);
    default:
        return {};
    }
}

std::size_t FileTreeModel::AddPath(const std::wstring& path, std::wstring& error)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!ReadAttributes(path, data))
    {
        if (error.empty())
        {
            error = L"读取路径属性失败，错误码：" + std::to_wstring(GetLastError());
        }
        return kInvalidIndex;
    }

    std::filesystem::path filePath(path);
    FileTreeNode node;
    node.fullPath = path;
    node.name = filePath.filename().wstring();
    if (node.name.empty())
    {
        node.name = filePath.root_name().wstring();
        if (node.name.empty())
        {
            node.name = path;
        }
    }
    node.isDirectory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    node.lastWriteTime = data.ftLastWriteTime;
    // 目录显示大小必须由下面的文件和目录汇总，不能把文件系统返回的目录元数据大小混入统计。
    node.size = node.isDirectory
        ? 0
        : ((static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow);

    const std::size_t nodeIndex = m_nodes.size();
    m_nodes.push_back(std::move(node));

    // A 或 B 的根路径本身可能是链接，需要跟随一次才能展示其内容；
    // 子节点中的重解析点仍不展开，避免目录链接互相引用形成无限递归。
    const bool isNestedReparsePoint = nodeIndex != 0 &&
        (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    if (!m_nodes[nodeIndex].isDirectory || isNestedReparsePoint)
    {
        return nodeIndex;
    }

    std::error_code iterateError;
    std::vector<std::filesystem::directory_entry> entries;
    for (std::filesystem::directory_iterator iterator(
             filePath, std::filesystem::directory_options::skip_permission_denied, iterateError), end;
         !iterateError && iterator != end;
         iterator.increment(iterateError))
    {
        entries.push_back(*iterator);
    }
    if (iterateError && error.empty())
    {
        const std::string detail = iterateError.message();
        error = L"部分目录无法读取：" + std::wstring(detail.begin(), detail.end());
    }
    std::sort(entries.begin(), entries.end(), EntryLess);

    for (const auto& entry : entries)
    {
        const std::size_t childIndex = AddPath(entry.path().wstring(), error);
        if (childIndex == kInvalidIndex)
        {
            continue;
        }
        m_nodes[nodeIndex].children.push_back(childIndex);

        // 防止极端大目录的统计值溢出，同时仍让界面展示可识别的最大值。
        const unsigned long long childSize = m_nodes[childIndex].size;
        const unsigned long long currentSize = m_nodes[nodeIndex].size;
        m_nodes[nodeIndex].size = ((std::numeric_limits<unsigned long long>::max)() - currentSize < childSize)
            ? (std::numeric_limits<unsigned long long>::max)()
            : currentSize + childSize;
    }
    return nodeIndex;
}

std::wstring FileTreeModel::FormatSize(unsigned long long bytes)
{
    static constexpr const wchar_t* units[] = { L"B", L"KB", L"MB", L"GB", L"TB", L"PB" };
    long double value = static_cast<long double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0L && unit + 1 < _countof(units))
    {
        value /= 1024.0L;
        ++unit;
    }

    std::wostringstream stream;
    if (unit == 0)
    {
        stream << bytes << L' ' << units[unit];
    }
    else
    {
        stream << std::fixed << std::setprecision(value >= 100.0L ? 0 : 2) << value << L' ' << units[unit];
    }
    return stream.str();
}

std::wstring FileTreeModel::FormatTime(const FILETIME& value)
{
    SYSTEMTIME utc{};
    SYSTEMTIME local{};
    if (!FileTimeToSystemTime(&value, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local))
    {
        return L"-";
    }

    wchar_t date[64]{};
    wchar_t time[64]{};
    if (GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &local, L"yyyy-MM-dd", date, _countof(date), nullptr) == 0 ||
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &local, L"HH:mm:ss", time, _countof(time)) == 0)
    {
        return L"-";
    }
    return std::wstring(date) + L" " + time;
}
}
