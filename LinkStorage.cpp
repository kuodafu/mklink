#include "LinkStorage.h"

#include <windows.h>
#include <shlobj.h>

#include <json/CJson_cJSON.h>

#include <filesystem>
#include <string>

namespace file_link
{
namespace
{
/**
 * @brief 读取受最大长度限制的二进制文件。
 * @param path 文件完整路径。
 * @param contents 接收 UTF-8 JSON 文本。
 * @param error 接收失败说明。
 * @return 读取完成时返回 true。
 */
bool ReadTextFile(const std::wstring& path, std::string& contents, std::wstring& error)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        error = L"无法打开历史文件，错误码：" + std::to_wstring(GetLastError());
        return false;
    }

    LARGE_INTEGER size{};
    constexpr LONGLONG maxFileSize = 4LL * 1024 * 1024;
    const bool sizeValid = GetFileSizeEx(file, &size) != FALSE && size.QuadPart >= 0 && size.QuadPart <= maxFileSize;
    if (!sizeValid)
    {
        CloseHandle(file);
        error = L"历史文件大小无效或超过 4 MB。";
        return false;
    }

    contents.assign(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD read{};
    const bool readOk = contents.empty() || ReadFile(file, contents.data(), static_cast<DWORD>(contents.size()), &read, nullptr) != FALSE;
    CloseHandle(file);
    if (!readOk || read != contents.size())
    {
        error = L"读取历史文件失败。";
        return false;
    }
    return true;
}

/**
 * @brief 通过同目录临时文件原子替换目标 JSON。
 * @param path 目标路径。
 * @param text 要写入的 UTF-8 JSON。
 * @param error 接收失败说明。
 * @return 临时文件刷新并替换成功时返回 true。
 */
bool WriteTextFileAtomically(const std::wstring& path, const std::string& text, std::wstring& error)
{
    const std::filesystem::path target(path);
    std::error_code directoryError;
    std::filesystem::create_directories(target.parent_path(), directoryError);
    if (directoryError)
    {
        error = L"无法创建历史目录。";
        return false;
    }

    const std::wstring temporary = path + L".tmp";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        error = L"无法创建历史临时文件，错误码：" + std::to_wstring(GetLastError());
        return false;
    }

    DWORD written{};
    const bool writeOk = text.empty() || WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != FALSE;
    const bool flushOk = writeOk && written == text.size() && FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    if (!flushOk)
    {
        error = L"写入历史临时文件失败。";
        return false;
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        error = L"替换历史文件失败，错误码：" + std::to_wstring(GetLastError());
        return false;
    }
    return true;
}

/**
 * @brief 将链接类型转换为稳定 JSON 数值。
 * @param type 链接类型。
 * @return 文件返回 0，目录返回 1。
 */
int ToJsonType(LinkType type)
{
    return type == LinkType::Directory ? 1 : 0;
}
}

std::wstring LinkStorage::GetDefaultStoragePath()
{
    PWSTR localAppData{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData)))
    {
        return {};
    }
    const std::filesystem::path result = std::filesystem::path(localAppData) / L"FileLink" / L"links.json";
    CoTaskMemFree(localAppData);
    return result.wstring();
}

bool LinkStorage::Load(std::vector<LinkRecord>& records, LinkSettings& settings, std::wstring& error) const
{
    records.clear();
    settings = {};
    error.clear();
    const std::wstring path = GetDefaultStoragePath();
    if (path.empty())
    {
        error = L"无法定位本地应用数据目录。";
        return false;
    }
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        const DWORD lastError = GetLastError();
        if (lastError == ERROR_FILE_NOT_FOUND || lastError == ERROR_PATH_NOT_FOUND)
        {
            return true;
        }
        error = L"无法访问历史文件，错误码：" + std::to_wstring(lastError);
        return false;
    }

    std::string content;
    if (!ReadTextFile(path, content, error))
    {
        return false;
    }
    CJson_cJSON document;
    if (!document.Parse(content) || !document.IsObject())
    {
        error = L"历史 JSON 格式无效，已保留原文件。";
        return false;
    }

    // 设置节点是可选的，以兼容旧版本只保存 links 的历史文件。
    const CJson_cJSON savedSettings = document.GetObjectItem("settings");
    if (savedSettings.IsObject())
    {
        savedSettings.GetValue("sourcePath", settings.sourcePath);
        savedSettings.GetValue("targetPath", settings.targetPath);
    }

    const CJson_cJSON items = document.GetObjectItem("links");
    if (!items.IsArray())
    {
        error = L"历史 JSON 缺少 links 数组。";
        return false;
    }
    for (std::size_t index = 0; index < items.Size(); ++index)
    {
        const CJson_cJSON item = items.GetObjectItem(index);
        LinkRecord record;
        int type{};
        if (!item.IsObject() ||
            !item.GetValue("linkPath", record.linkPath) ||
            !item.GetValue("targetPath", record.targetPath) ||
            !item.GetValue("type", type) ||
            !item.GetValue("createdAt", record.createdAt) ||
            (type != 0 && type != 1))
        {
            continue;
        }
        record.type = type == 1 ? LinkType::Directory : LinkType::File;
        records.push_back(std::move(record));
    }
    return true;
}

bool LinkStorage::Save(const std::vector<LinkRecord>& records, const LinkSettings& settings, std::wstring& error) const
{
    CJson_cJSON root = CJson_cJSON::CreateObject();
    CJson_cJSON savedSettings = CJson_cJSON::CreateObject();
    CJson_cJSON items = CJson_cJSON::CreateArray();
    if (!root || !savedSettings || !items || !root.AddValue("version", 2) ||
        !savedSettings.AddValue("sourcePath", settings.sourcePath) ||
        !savedSettings.AddValue("targetPath", settings.targetPath) ||
        !root.AddValue("settings", std::move(savedSettings)))
    {
        error = L"创建配置 JSON 对象失败。";
        return false;
    }

    for (const LinkRecord& record : records)
    {
        CJson_cJSON item = CJson_cJSON::CreateObject();
        if (!item ||
            !item.AddValue("linkPath", record.linkPath) ||
            !item.AddValue("targetPath", record.targetPath) ||
            !item.AddValue("type", ToJsonType(record.type)) ||
            !item.AddValue("createdAt", record.createdAt) ||
            !items.PushBack(std::move(item)))
        {
            error = L"写入历史 JSON 节点失败。";
            return false;
        }
    }
    if (!root.AddValue("links", std::move(items)))
    {
        error = L"写入链接数组失败。";
        return false;
    }

    std::string content;
    if (!root.Print(content, true))
    {
        error = L"序列化历史 JSON 失败。";
        return false;
    }
    const std::wstring path = GetDefaultStoragePath();
    if (path.empty())
    {
        error = L"无法定位本地应用数据目录。";
        return false;
    }
    return WriteTextFileAtomically(path, content, error);
}
}
