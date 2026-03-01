/**
 * @file llinventoryipcserver.cpp
 * @brief HTTP server exposing inventory state via IPC
 *
 * $LicenseInfo:firstyear=2024&license=viewerlgpl$
 */

#include "llviewerprecompiledheaders.h"

#include "llinventoryipcserver.h"

#include "lliohttpserver.h"
#include "llhttpnode.h"
#include "llinventorymodel.h"
#include "llviewerinventory.h"
#include "llinventoryfunctions.h"
#include "llagentdata.h"
#include "llappviewer.h"
#include "llpumpio.h"
#include "llassettype.h"
#include "llfoldertype.h"
#include "llfilesystem.h"
#include "llpermissions.h"

static std::string compute_unix_mode(const LLPermissions& perms)
{
    if (perms.allowModifyBy(gAgentID))
        return "0644";
    else
        return "0444";
}

LLIOServerSocket* LLInventoryIPCServer::sServerSocket = NULL;
bool              LLInventoryIPCServer::sRunning      = false;

bool LLInventoryIPCServer::start(U32 port)
{
    if (sRunning)
    {
        LL_WARNS("InventoryIPC") << "Server already running on port " << port << LL_ENDL;
        return false;
    }

    LLPumpIO* pump = gServicePump;
    if (!pump)
    {
        LL_WARNS("InventoryIPC") << "gServicePump not available" << LL_ENDL;
        return false;
    }

    LLHTTPNode& root = LLIOHTTPServer::create(gAPRPoolp, *pump, port);

    root.addNode("inventory", new LLInventoryRootNode());
    root.addNode("inventory/health", new LLInventoryHealthNode());
    root.addNode("inventory/tree", new LLInventoryTreeNode());
    root.addNode("inventory/resolve", new LLInventoryResolveNode());
    root.addNode("inventory/folder", new LLInventoryCreateFolderNode());
    root.addNode("inventory/folder/<uuid>", new LLInventoryFolderNode());
    root.addNode("inventory/folder/<uuid>/copy", new LLInventoryCopyFolderNode());
    root.addNode("inventory/item/<uuid>", new LLInventoryItemNode());
    root.addNode("inventory/item/<uuid>/copy", new LLInventoryCopyItemNode());

    sRunning = true;
    LL_INFOS("InventoryIPC") << "Inventory IPC server started on port " << port << LL_ENDL;

    return true;
}

void LLInventoryIPCServer::stop()
{
    if (sServerSocket)
    {
        delete sServerSocket;
        sServerSocket = NULL;
    }
    sRunning = false;
}

void LLInventoryRootNode::get(ResponsePtr response, const LLSD& context) const
{
    LLSD result;
    result["my_inventory"] = gInventory.getRootFolderID().asString();
    result["library"]      = gInventory.getLibraryRootFolderID().asString();
    response->result(result);
}

void LLInventoryFolderNode::get(ResponsePtr response, const LLSD& context) const
{
    LLUUID folder_id;

    if (context.has(CONTEXT_REQUEST) && context[CONTEXT_REQUEST].has(CONTEXT_WILDCARD) &&
        context[CONTEXT_REQUEST][CONTEXT_WILDCARD].has("uuid"))
    {
        folder_id = LLUUID(context[CONTEXT_REQUEST][CONTEXT_WILDCARD]["uuid"].asString());
    }
    else if (context.has("wildcard") && context["wildcard"].has("uuid"))
    {
        folder_id = LLUUID(context["wildcard"]["uuid"].asString());
    }
    else
    {
        response->result(LLSD::emptyMap());
        return;
    }

    LLViewerInventoryCategory* cat = gInventory.getCategory(folder_id);
    if (!cat)
    {
        response->result(LLSD::emptyMap());
        return;
    }

    LLSD result;
    result["uuid"]        = folder_id.asString();
    result["name"]        = cat->getName();
    result["type"]        = LLFolderType::lookup(cat->getPreferredType());
    result["parent_uuid"] = cat->getParentUUID().asString();

    LLInventoryModel::cat_array_t*  cat_array  = NULL;
    LLInventoryModel::item_array_t* item_array = NULL;

    gInventory.getDirectDescendentsOf(folder_id, cat_array, item_array);

    LLSD children(LLSD::emptyArray());

    if (cat_array)
    {
        for (LLInventoryModel::cat_array_t::const_iterator it = cat_array->begin(); it != cat_array->end(); ++it)
        {
            LLViewerInventoryCategory* child_cat = *it;
            LLSD                       child;
            child["uuid"]      = child_cat->getUUID().asString();
            child["name"]      = child_cat->getName();
            child["type"]      = "folder";
            child["item_type"] = LLFolderType::lookup(child_cat->getPreferredType());
            children.append(child);
        }
    }

    if (item_array)
    {
        for (LLInventoryModel::item_array_t::const_iterator it = item_array->begin(); it != item_array->end(); ++it)
        {
            LLViewerInventoryItem* child_item = *it;
            LLSD                   child;
            child["uuid"]      = child_item->getUUID().asString();
            child["name"]      = child_item->getName();
            child["type"]      = "item";
            child["item_type"] = LLAssetType::lookup(child_item->getType());
            children.append(child);
        }
    }

    result["children"] = children;
    response->result(result);
}

bool LLInventoryFolderNode::validate(const std::string& name, LLSD& context) const
{
    if (!LLUUID::validate(name))
        return false;
    LLUUID uuid(name);
    return gInventory.getCategory(uuid) != NULL;
}

void LLInventoryFolderNode::put(ResponsePtr response, const LLSD& context, const LLSD& input) const
{
    LLUUID folder_id;

    if (context.has(CONTEXT_REQUEST) && context[CONTEXT_REQUEST].has(CONTEXT_WILDCARD) &&
        context[CONTEXT_REQUEST][CONTEXT_WILDCARD].has("uuid"))
    {
        folder_id = LLUUID(context[CONTEXT_REQUEST][CONTEXT_WILDCARD]["uuid"].asString());
    }
    else if (context.has("wildcard") && context["wildcard"].has("uuid"))
    {
        folder_id = LLUUID(context["wildcard"]["uuid"].asString());
    }
    else
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing folder UUID";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    LLViewerInventoryCategory* cat = gInventory.getCategory(folder_id);
    if (!cat)
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Folder not found";
        result["uuid"]   = folder_id.asString();
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    bool has_rename = input.has("name") && !input["name"].asString().empty();
    bool has_move   = input.has("parent_uuid");

    if (!has_rename && !has_move)
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing 'name' or 'parent_uuid' in request body";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    LLUUID new_parent_id;
    if (has_move)
    {
        new_parent_id                         = LLUUID(input["parent_uuid"].asString());
        LLViewerInventoryCategory* new_parent = gInventory.getCategory(new_parent_id);
        if (!new_parent)
        {
            LLSD result;
            result["status"]      = "error";
            result["error"]       = "Target folder not found";
            result["parent_uuid"] = new_parent_id.asString();
            response->status(404, "Not Found");
            response->result(result);
            return;
        }
    }

    std::string new_name;
    if (has_rename)
    {
        new_name = input["name"].asString();
    }

    if (has_rename && !has_move)
    {
        rename_category(&gInventory, folder_id, new_name);
        LLSD result;
        result["status"] = "ok";
        result["uuid"]   = folder_id.asString();
        result["name"]   = new_name;
        response->result(result);
        return;
    }

    if (has_move && !has_rename)
    {
        if (cat->getParentUUID() == new_parent_id)
        {
            LLSD result;
            result["status"]      = "ok";
            result["uuid"]        = folder_id.asString();
            result["parent_uuid"] = new_parent_id.asString();
            result["message"]     = "Folder already in target location";
            response->result(result);
            return;
        }

        gInventory.changeCategoryParent(cat, new_parent_id, false);

        LLSD result;
        result["status"]      = "ok";
        result["uuid"]        = folder_id.asString();
        result["parent_uuid"] = new_parent_id.asString();
        response->result(result);
        return;
    }

    if (cat->getParentUUID() != new_parent_id)
    {
        gInventory.changeCategoryParent(cat, new_parent_id, false);
    }
    rename_category(&gInventory, folder_id, new_name);

    LLSD result;
    result["status"]      = "ok";
    result["uuid"]        = folder_id.asString();
    result["name"]        = new_name;
    result["parent_uuid"] = new_parent_id.asString();
    response->result(result);
}

void LLInventoryFolderNode::del(ResponsePtr response, const LLSD& context) const
{
    LLUUID folder_id;

    if (context.has(CONTEXT_REQUEST) && context[CONTEXT_REQUEST].has(CONTEXT_WILDCARD) &&
        context[CONTEXT_REQUEST][CONTEXT_WILDCARD].has("uuid"))
    {
        folder_id = LLUUID(context[CONTEXT_REQUEST][CONTEXT_WILDCARD]["uuid"].asString());
    }
    else if (context.has("wildcard") && context["wildcard"].has("uuid"))
    {
        folder_id = LLUUID(context["wildcard"]["uuid"].asString());
    }
    else
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing folder UUID";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    LLViewerInventoryCategory* cat = gInventory.getCategory(folder_id);
    if (!cat)
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Folder not found";
        result["uuid"]   = folder_id.asString();
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    remove_inventory_category(folder_id,
                              new LLBoostFuncInventoryCallback(
                                  [response, folder_id](const LLUUID&) mutable
                                  {
                                      LLSD result;
                                      result["status"] = "ok";
                                      result["uuid"]   = folder_id.asString();
                                      response->result(result);
                                  }));
}

void LLInventoryItemNode::get(ResponsePtr response, const LLSD& context) const
{
    LLUUID item_id;

    if (context.has(CONTEXT_REQUEST) && context[CONTEXT_REQUEST].has(CONTEXT_WILDCARD) &&
        context[CONTEXT_REQUEST][CONTEXT_WILDCARD].has("uuid"))
    {
        item_id = LLUUID(context[CONTEXT_REQUEST][CONTEXT_WILDCARD]["uuid"].asString());
    }
    else if (context.has("wildcard") && context["wildcard"].has("uuid"))
    {
        item_id = LLUUID(context["wildcard"]["uuid"].asString());
    }
    else
    {
        response->result(LLSD::emptyMap());
        return;
    }

    LLViewerInventoryItem* item = gInventory.getItem(item_id);
    if (!item)
    {
        response->result(LLSD::emptyMap());
        return;
    }

    LLSD result          = item->asLLSD();
    result["asset_uuid"] = item->getAssetUUID().asString();
    result["asset_type"] = LLAssetType::lookup(item->getType());

    const LLPermissions& perms        = item->getPermissions();
    result["permissions"]["copy"]     = perms.allowCopyBy(gAgentID);
    result["permissions"]["modify"]   = perms.allowModifyBy(gAgentID);
    result["permissions"]["transfer"] = perms.allowTransferTo(gAgentID);
    result["permissions"]["owner"]    = perms.getOwner().asString();
    result["unix_mode"]               = compute_unix_mode(perms);

    response->result(result);
}

bool LLInventoryItemNode::validate(const std::string& name, LLSD& context) const
{
    if (!LLUUID::validate(name))
        return false;
    LLUUID uuid(name);
    return gInventory.getItem(uuid) != NULL;
}

void LLInventoryItemNode::put(ResponsePtr response, const LLSD& context, const LLSD& input) const
{
    LLUUID item_id;

    if (context.has(CONTEXT_REQUEST) && context[CONTEXT_REQUEST].has(CONTEXT_WILDCARD) &&
        context[CONTEXT_REQUEST][CONTEXT_WILDCARD].has("uuid"))
    {
        item_id = LLUUID(context[CONTEXT_REQUEST][CONTEXT_WILDCARD]["uuid"].asString());
    }
    else if (context.has("wildcard") && context["wildcard"].has("uuid"))
    {
        item_id = LLUUID(context["wildcard"]["uuid"].asString());
    }
    else
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing item UUID";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    LLViewerInventoryItem* item = gInventory.getItem(item_id);
    if (!item)
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Item not found";
        result["uuid"]   = item_id.asString();
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    bool has_rename = input.has("name") && !input["name"].asString().empty();
    bool has_move   = input.has("parent_uuid");

    if (!has_rename && !has_move)
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing 'name' or 'parent_uuid' in request body";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    LLUUID new_parent_id;
    if (has_move)
    {
        new_parent_id                         = LLUUID(input["parent_uuid"].asString());
        LLViewerInventoryCategory* new_parent = gInventory.getCategory(new_parent_id);
        if (!new_parent)
        {
            LLSD result;
            result["status"]      = "error";
            result["error"]       = "Target folder not found";
            result["parent_uuid"] = new_parent_id.asString();
            response->status(404, "Not Found");
            response->result(result);
            return;
        }
    }

    std::string new_name;
    if (has_rename)
    {
        new_name = input["name"].asString();
    }

    if (has_rename && !has_move)
    {
        LLSD updates;
        updates["name"] = new_name;
        update_inventory_item(item_id, updates, nullptr);
        LLSD result;
        result["status"] = "ok";
        result["uuid"]   = item_id.asString();
        result["name"]   = new_name;
        response->result(result);
        return;
    }

    if (has_move && !has_rename)
    {
        if (item->getParentUUID() == new_parent_id)
        {
            LLSD result;
            result["status"]      = "ok";
            result["uuid"]        = item_id.asString();
            result["parent_uuid"] = new_parent_id.asString();
            result["message"]     = "Item already in target location";
            response->result(result);
            return;
        }

        gInventory.changeItemParent(item, new_parent_id, false);

        LLSD result;
        result["status"]      = "ok";
        result["uuid"]        = item_id.asString();
        result["parent_uuid"] = new_parent_id.asString();
        response->result(result);
        return;
    }

    if (item->getParentUUID() != new_parent_id)
    {
        gInventory.changeItemParent(item, new_parent_id, false);
    }
    LLSD updates;
    updates["name"] = new_name;
    update_inventory_item(item_id, updates, nullptr);

    LLSD result;
    result["status"]      = "ok";
    result["uuid"]        = item_id.asString();
    result["name"]        = new_name;
    result["parent_uuid"] = new_parent_id.asString();
    response->result(result);
}

void LLInventoryItemNode::del(ResponsePtr response, const LLSD& context) const
{
    LLUUID item_id;

    if (context.has(CONTEXT_REQUEST) && context[CONTEXT_REQUEST].has(CONTEXT_WILDCARD) &&
        context[CONTEXT_REQUEST][CONTEXT_WILDCARD].has("uuid"))
    {
        item_id = LLUUID(context[CONTEXT_REQUEST][CONTEXT_WILDCARD]["uuid"].asString());
    }
    else if (context.has("wildcard") && context["wildcard"].has("uuid"))
    {
        item_id = LLUUID(context["wildcard"]["uuid"].asString());
    }
    else
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing item UUID";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    LLViewerInventoryItem* item = gInventory.getItem(item_id);
    if (!item)
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Item not found";
        result["uuid"]   = item_id.asString();
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    remove_inventory_item(item_id,
                          new LLBoostFuncInventoryCallback(
                              [response, item_id](const LLUUID&) mutable
                              {
                                  LLSD result;
                                  result["status"] = "ok";
                                  result["uuid"]   = item_id.asString();
                                  response->result(result);
                              }));
}

void LLInventoryHealthNode::get(ResponsePtr response, const LLSD& context) const
{
    LLSD result;
    result["status"] = "ok";
    response->result(result);
}

void LLInventoryTreeNode::get(ResponsePtr response, const LLSD& context) const
{
    LLSD result(LLSD::emptyArray());

    LLSD my_inv;
    my_inv["uuid"] = gInventory.getRootFolderID().asString();
    my_inv["name"] = "My Inventory";
    my_inv["type"] = "root";
    buildFolderTree(my_inv, gInventory.getRootFolderID());
    result.append(my_inv);

    LLSD library;
    library["uuid"] = gInventory.getLibraryRootFolderID().asString();
    library["name"] = "Library";
    library["type"] = "root";
    buildFolderTree(library, gInventory.getLibraryRootFolderID());
    result.append(library);

    response->result(result);
}

void LLInventoryTreeNode::buildFolderTree(LLSD& result, const LLUUID& folder_id)
{
    LLInventoryModel::cat_array_t*  cat_array  = NULL;
    LLInventoryModel::item_array_t* item_array = NULL;

    gInventory.getDirectDescendentsOf(folder_id, cat_array, item_array);

    LLSD children(LLSD::emptyArray());

    if (cat_array)
    {
        for (LLInventoryModel::cat_array_t::const_iterator it = cat_array->begin(); it != cat_array->end(); ++it)
        {
            LLViewerInventoryCategory* child_cat = *it;
            LLSD                       child;
            child["uuid"]      = child_cat->getUUID().asString();
            child["name"]      = child_cat->getName();
            child["type"]      = "folder";
            child["item_type"] = LLFolderType::lookup(child_cat->getPreferredType());
            buildFolderTree(child, child_cat->getUUID());
            children.append(child);
        }
    }

    if (item_array)
    {
        for (LLInventoryModel::item_array_t::const_iterator it = item_array->begin(); it != item_array->end(); ++it)
        {
            LLViewerInventoryItem* child_item = *it;
            LLSD                   child;
            child["uuid"]       = child_item->getUUID().asString();
            child["name"]       = child_item->getName();
            child["type"]       = "item";
            child["item_type"]  = LLAssetType::lookup(child_item->getType());
            child["asset_uuid"] = child_item->getAssetUUID().asString();
            child["asset_type"] = LLAssetType::lookup(child_item->getType());
            children.append(child);
        }
    }

    result["children"] = children;
}

void LLInventoryResolveNode::get(ResponsePtr response, const LLSD& context) const
{
    std::string path;

    if (context.has(CONTEXT_REQUEST) && context[CONTEXT_REQUEST].has(CONTEXT_QUERY_STRING))
    {
        std::string query    = context[CONTEXT_REQUEST][CONTEXT_QUERY_STRING].asString();
        size_t      path_pos = query.find("path=");
        if (path_pos != std::string::npos)
        {
            size_t start = path_pos + 5;
            size_t end   = query.find('&', start);
            if (end == std::string::npos)
            {
                end = query.length();
            }
            path = query.substr(start, end - start);

            for (size_t i = 0; i < path.length(); ++i)
            {
                if (path[i] == '+' || (path[i] == '%' && i + 2 < path.length()))
                {
                    if (path[i] == '+')
                    {
                        path[i] = ' ';
                    }
                    else if (path[i] == '%')
                    {
                        std::string hex     = path.substr(i + 1, 2);
                        char        decoded = static_cast<char>(std::strtol(hex.c_str(), nullptr, 16));
                        path.replace(i, 3, 1, decoded);
                    }
                }
            }
        }
    }

    if (path.empty())
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing 'path' query parameter";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    if (!path.empty() && path[0] == '/')
    {
        path = path.substr(1);
    }

    std::vector<std::string> segments;
    std::istringstream       path_stream(path);
    std::string              segment;
    while (std::getline(path_stream, segment, '/'))
    {
        if (!segment.empty())
        {
            segments.push_back(segment);
        }
    }

    if (segments.empty())
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Empty path";
        result["path"]   = path;
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    LLUUID             current_id;
    const std::string& root_name = segments[0];

    if (root_name == "My Inventory")
    {
        current_id = gInventory.getRootFolderID();
    }
    else if (root_name == "Library")
    {
        current_id = gInventory.getLibraryRootFolderID();
    }
    else
    {
        LLSD result;
        result["status"] = "not_found";
        result["error"]  = "Unknown root folder. Expected 'My Inventory' or 'Library'";
        result["path"]   = path;
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    if (current_id.isNull())
    {
        LLSD result;
        result["status"] = "not_found";
        result["error"]  = "Root folder not available";
        result["path"]   = path;
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    for (size_t i = 1; i < segments.size(); ++i)
    {
        const std::string& target_name = segments[i];

        LLInventoryModel::cat_array_t*  cat_array  = NULL;
        LLInventoryModel::item_array_t* item_array = NULL;
        gInventory.getDirectDescendentsOf(current_id, cat_array, item_array);

        bool found = false;

        if (cat_array)
        {
            for (LLInventoryModel::cat_array_t::const_iterator it = cat_array->begin(); it != cat_array->end(); ++it)
            {
                LLViewerInventoryCategory* cat = *it;
                if (cat->getName() == target_name)
                {
                    current_id = cat->getUUID();
                    found      = true;
                    break;
                }
            }
        }

        if (!found && item_array)
        {
            for (LLInventoryModel::item_array_t::const_iterator it = item_array->begin(); it != item_array->end(); ++it)
            {
                LLViewerInventoryItem* item = *it;
                if (item->getName() == target_name)
                {
                    LLSD result;
                    result["status"] = "ok";
                    result["uuid"]   = item->getUUID().asString();
                    result["type"]   = "item";
                    result["name"]   = item->getName();
                    response->result(result);
                    return;
                }
            }
        }

        if (!found)
        {
            LLSD result;
            result["status"]      = "not_found";
            result["error"]       = "Path segment not found: '" + target_name + "'";
            result["path"]        = path;
            result["resolved_to"] = segments[i - 1];
            response->status(404, "Not Found");
            response->result(result);
            return;
        }
    }

    LLViewerInventoryCategory* final_cat = gInventory.getCategory(current_id);
    if (final_cat)
    {
        LLSD result;
        result["status"] = "ok";
        result["uuid"]   = current_id.asString();
        result["type"]   = "folder";
        result["name"]   = final_cat->getName();
        response->result(result);
        return;
    }

    LLSD result;
    result["status"] = "not_found";
    result["error"]  = "Final object not found";
    result["path"]   = path;
    response->status(404, "Not Found");
    response->result(result);
}

void LLInventoryCreateFolderNode::post(ResponsePtr response, const LLSD& context, const LLSD& input) const
{
    if (!input.has("parent_uuid"))
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing 'parent_uuid' in request body";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    if (!input.has("name"))
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing 'name' in request body";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    LLUUID              parent_id(input["parent_uuid"].asString());
    std::string         folder_name = input["name"].asString();
    LLFolderType::EType folder_type = LLFolderType::FT_NONE;

    if (input.has("type") && input["type"].isInteger())
    {
        folder_type = static_cast<LLFolderType::EType>(input["type"].asInteger());
    }

    LLViewerInventoryCategory* parent_cat = gInventory.getCategory(parent_id);
    if (!parent_cat)
    {
        LLSD result;
        result["status"]      = "error";
        result["error"]       = "Parent folder not found";
        result["parent_uuid"] = parent_id.asString();
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    gInventory.createNewCategory(parent_id, folder_type, folder_name,
                                 [response, folder_name, parent_id](const LLUUID& new_folder_id) mutable
                                 {
                                     if (new_folder_id.isNull())
                                     {
                                         LLSD result;
                                         result["status"]      = "error";
                                         result["error"]       = "Failed to create folder";
                                         result["parent_uuid"] = parent_id.asString();
                                         result["name"]        = folder_name;
                                         response->status(500, "Internal Server Error");
                                         response->result(result);
                                         return;
                                     }

                                     LLSD result;
                                     result["status"]      = "ok";
                                     result["uuid"]        = new_folder_id.asString();
                                     result["name"]        = folder_name;
                                     result["parent_uuid"] = parent_id.asString();
                                     response->result(result);
                                 });
}

bool LLInventoryCopyFolderNode::validate(const std::string& name, LLSD& context) const
{
    LLUUID folder_id(name);
    if (!folder_id.isNull())
    {
        context["folder_id"] = folder_id;
        return true;
    }
    return false;
}

void LLInventoryCopyFolderNode::post(ResponsePtr response, const LLSD& context, const LLSD& input) const
{
    LLUUID folder_id;

    if (context.has("folder_id"))
    {
        folder_id = context["folder_id"].asUUID();
    }
    else if (context.has(CONTEXT_REQUEST) && context[CONTEXT_REQUEST].has(CONTEXT_WILDCARD) &&
             context[CONTEXT_REQUEST][CONTEXT_WILDCARD].has("uuid"))
    {
        folder_id = LLUUID(context[CONTEXT_REQUEST][CONTEXT_WILDCARD]["uuid"].asString());
    }
    else if (context.has("wildcard") && context["wildcard"].has("uuid"))
    {
        folder_id = LLUUID(context["wildcard"]["uuid"].asString());
    }
    else
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing folder UUID";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    if (!input.has("parent_uuid"))
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing 'parent_uuid' in request body";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    LLUUID dest_parent_id(input["parent_uuid"].asString());

    LLViewerInventoryCategory* src_cat = gInventory.getCategory(folder_id);
    if (!src_cat)
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Source folder not found";
        result["uuid"]   = folder_id.asString();
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    LLViewerInventoryCategory* dest_parent = gInventory.getCategory(dest_parent_id);
    if (!dest_parent)
    {
        LLSD result;
        result["status"]      = "error";
        result["error"]       = "Destination folder not found";
        result["parent_uuid"] = dest_parent_id.asString();
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    LLInventoryModel::cat_array_t  sub_cats;
    LLInventoryModel::item_array_t sub_items;
    gInventory.collectDescendents(folder_id, sub_cats, sub_items, false);

    LLSD no_copy_items;
    for (const auto& item : sub_items)
    {
        if (!item->getPermissions().allowCopyBy(gAgentID))
        {
            LLSD item_info;
            item_info["uuid"] = item->getUUID().asString();
            item_info["name"] = item->getName();
            no_copy_items.append(item_info);
        }
    }

    if (no_copy_items.size() > 0)
    {
        LLSD result;
        result["status"]        = "error";
        result["error"]         = "Permission denied: folder contains non-copyable items";
        result["source_uuid"]   = folder_id.asString();
        result["source_name"]   = src_cat->getName();
        result["no_copy_items"] = no_copy_items;
        response->status(403, "Forbidden");
        response->result(result);
        return;
    }

    std::string new_name;
    if (input.has("name") && !input["name"].asString().empty())
    {
        new_name = input["name"].asString();
    }
    else
    {
        new_name = src_cat->getName();
    }

    copy_inventory_category(&gInventory, src_cat, dest_parent_id, LLUUID::null, false,
                            [response, folder_id, new_name, dest_parent_id](const LLUUID& new_folder_id) mutable
                            {
                                if (new_folder_id.isNull())
                                {
                                    LLSD result;
                                    result["status"]      = "error";
                                    result["error"]       = "Failed to copy folder";
                                    result["source_uuid"] = folder_id.asString();
                                    response->status(500, "Internal Server Error");
                                    response->result(result);
                                    return;
                                }

                                if (!new_name.empty())
                                {
                                    rename_category(&gInventory, new_folder_id, new_name);
                                }

                                LLSD result;
                                result["status"]      = "ok";
                                result["uuid"]        = new_folder_id.asString();
                                result["source_uuid"] = folder_id.asString();
                                result["name"]        = new_name;
                                result["parent_uuid"] = dest_parent_id.asString();
                                response->result(result);
                            });
}

bool LLInventoryCopyItemNode::validate(const std::string& name, LLSD& context) const
{
    LLUUID item_id(name);
    if (!item_id.isNull())
    {
        context["item_id"] = item_id;
        return true;
    }
    return false;
}

void LLInventoryCopyItemNode::post(ResponsePtr response, const LLSD& context, const LLSD& input) const
{
    LLUUID item_id;

    if (context.has("item_id"))
    {
        item_id = context["item_id"].asUUID();
    }
    else if (context.has(CONTEXT_REQUEST) && context[CONTEXT_REQUEST].has(CONTEXT_WILDCARD) &&
             context[CONTEXT_REQUEST][CONTEXT_WILDCARD].has("uuid"))
    {
        item_id = LLUUID(context[CONTEXT_REQUEST][CONTEXT_WILDCARD]["uuid"].asString());
    }
    else if (context.has("wildcard") && context["wildcard"].has("uuid"))
    {
        item_id = LLUUID(context["wildcard"]["uuid"].asString());
    }
    else
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing item UUID";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    if (!input.has("parent_uuid"))
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Missing 'parent_uuid' in request body";
        response->status(400, "Bad Request");
        response->result(result);
        return;
    }

    LLUUID dest_parent_id(input["parent_uuid"].asString());

    LLViewerInventoryItem* src_item = gInventory.getItem(item_id);
    if (!src_item)
    {
        LLSD result;
        result["status"] = "error";
        result["error"]  = "Source item not found";
        result["uuid"]   = item_id.asString();
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    if (!src_item->getPermissions().allowCopyBy(gAgentID))
    {
        LLSD result;
        result["status"]      = "error";
        result["error"]       = "Permission denied: item is not copyable";
        result["source_uuid"] = item_id.asString();
        result["source_name"] = src_item->getName();
        response->status(403, "Forbidden");
        response->result(result);
        return;
    }

    LLViewerInventoryCategory* dest_parent = gInventory.getCategory(dest_parent_id);
    if (!dest_parent)
    {
        LLSD result;
        result["status"]      = "error";
        result["error"]       = "Destination folder not found";
        result["parent_uuid"] = dest_parent_id.asString();
        response->status(404, "Not Found");
        response->result(result);
        return;
    }

    std::string new_name;
    if (input.has("name") && !input["name"].asString().empty())
    {
        new_name = input["name"].asString();
    }
    else
    {
        new_name = src_item->getName();
    }

    copy_inventory_item(gAgentID, gAgentID, item_id, dest_parent_id, new_name,
                        new LLBoostFuncInventoryCallback(
                            [response, item_id, new_name, dest_parent_id](const LLUUID& new_item_id) mutable
                            {
                                if (new_item_id.isNull())
                                {
                                    LLSD result;
                                    result["status"]      = "error";
                                    result["error"]       = "Failed to copy item";
                                    result["source_uuid"] = item_id.asString();
                                    response->status(500, "Internal Server Error");
                                    response->result(result);
                                    return;
                                }

                                LLSD result;
                                result["status"]      = "ok";
                                result["uuid"]        = new_item_id.asString();
                                result["source_uuid"] = item_id.asString();
                                result["name"]        = new_name;
                                result["parent_uuid"] = dest_parent_id.asString();
                                response->result(result);
                            }));
}
