#pragma once

#include <string>

namespace file_link
{
/**
 * @brief 表示链接目标的文件系统对象类型。
 */
enum class LinkType
{
    File,
    Directory,
};

/**
 * @brief 一条由本程序创建或记录的文件系统链接。
 */
struct LinkRecord
{
    std::wstring linkPath;
    std::wstring targetPath;
    LinkType type{ LinkType::Directory };
    std::wstring createdAt;
};

/**
 * @brief 主窗口路径输入框的持久化设置。
 */
struct LinkSettings
{
    std::wstring sourcePath;
    std::wstring targetPath;
};
}
