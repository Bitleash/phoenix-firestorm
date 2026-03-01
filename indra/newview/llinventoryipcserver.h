/**
 * @file llinventoryipcserver.h
 * @brief HTTP server exposing inventory state via IPC
 *
 * $LicenseInfo:firstyear=2024&license=viewerlgpl$
 */

#ifndef LL_LLINVENTORYIPCSERVER_H
#define LL_LLINVENTORYIPCSERVER_H

#include "llhttpnode.h"
#include "llsd.h"

class LLIOServerSocket;

class LLInventoryIPCServer
{
public:
    static bool start(U32 port);
    static void stop();

private:
    static LLIOServerSocket* sServerSocket;
    static bool              sRunning;
};

class LLInventoryRootNode : public LLHTTPNode
{
public:
    virtual void get(ResponsePtr response, const LLSD& context) const;
};

class LLInventoryFolderNode : public LLHTTPNode
{
public:
    virtual void get(ResponsePtr response, const LLSD& context) const;
    virtual void put(ResponsePtr response, const LLSD& context, const LLSD& input) const;
    virtual void del(ResponsePtr response, const LLSD& context) const;
    virtual bool validate(const std::string& name, LLSD& context) const;
};

class LLInventoryItemNode : public LLHTTPNode
{
public:
    virtual void get(ResponsePtr response, const LLSD& context) const;
    virtual void put(ResponsePtr response, const LLSD& context, const LLSD& input) const;
    virtual void del(ResponsePtr response, const LLSD& context) const;
    virtual bool validate(const std::string& name, LLSD& context) const;
};

class LLInventoryHealthNode : public LLHTTPNode
{
public:
    virtual void get(ResponsePtr response, const LLSD& context) const;
};

class LLInventoryTreeNode : public LLHTTPNode
{
public:
    virtual void get(ResponsePtr response, const LLSD& context) const;

private:
    static void buildFolderTree(LLSD& result, const LLUUID& folder_id);
};

class LLInventoryResolveNode : public LLHTTPNode
{
public:
    virtual void get(ResponsePtr response, const LLSD& context) const;
};

class LLInventoryCreateFolderNode : public LLHTTPNode
{
public:
    virtual void post(ResponsePtr response, const LLSD& context, const LLSD& input) const;
};

class LLInventoryCopyFolderNode : public LLHTTPNode
{
public:
    virtual void post(ResponsePtr response, const LLSD& context, const LLSD& input) const;
    virtual bool validate(const std::string& name, LLSD& context) const;
};

class LLInventoryCopyItemNode : public LLHTTPNode
{
public:
    virtual void post(ResponsePtr response, const LLSD& context, const LLSD& input) const;
    virtual bool validate(const std::string& name, LLSD& context) const;
};

#endif // LL_LLINVENTORYIPCSERVER_H
