#pragma once
#include "../SDK/Engine_parameters.hpp"
#include "../SDK/ProjectBoundary_classes.hpp"
#include <windows.h>
#include <winhttp.h>
#ifdef GetCommandLine
#undef GetCommandLine
#endif
#include <chrono>
#pragma comment(lib,"winhttp.lib")
namespace brt::witness {
using namespace SDK;
// 只向本机档案服务传递一次性挑战，不暴露 PSK，不接受远端 URL。
inline bool Receive(UObject* object,const std::string& event,void* args){
    if(event!="Function Engine.PlayerController.ClientMessage"||!args)return false;
    auto* m=static_cast<Params::PlayerController_ClientMessage*>(args);
    static const auto tag=UKismetStringLibrary::Conv_StringToName(L"BrtPartyWitness1");
    if(m->Type!=tag)return false;
    auto* world=UWorld::GetWorld();
    if(!world||!world->NetDriver||!world->NetDriver->ServerConnection||
       world->NetDriver->ServerConnection->PlayerController!=object||!object||!object->IsA(APBPlayerController::StaticClass())||
       !static_cast<APBPlayerController*>(object)->IsLocalPlayerController())return true;
    const auto text=m->S.ToString();
    if(text.size()!=77||text.substr(0,4)!="pve-"||text[40]!=':'||
       text.substr(4,36).find_first_not_of("0123456789abcdefABCDEF-")!=std::string::npos||
       text.substr(41).find_first_not_of("0123456789abcdefABCDEF-")!=std::string::npos)return true;
    static std::chrono::steady_clock::time_point next{};
    const auto now=std::chrono::steady_clock::now();if(now<next)return true;next=now+std::chrono::milliseconds(500);
    struct Handle{HINTERNET v;~Handle(){if(v)WinHttpCloseHandle(v);}};
    Handle h{WinHttpOpen(L"BRT party witness",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,0)};
    if(!h.v||!WinHttpSetTimeouts(h.v,100,150,150,250))return true;
    Handle conn{WinHttpConnect(h.v,L"127.0.0.1",8000,0)};if(!conn.v)return true;
    Handle req{WinHttpOpenRequest(conn.v,L"POST",L"/api/brt/v1/party/witness",nullptr,nullptr,nullptr,0)};
    DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if(!req.v||!WinHttpSetOption(req.v,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy)))return true;
    auto body=std::string("{\"roomId\":\"")+text.substr(0,40)+"\",\"connectionId\":\""+text.substr(41)+"\"}";
    if(WinHttpSendRequest(req.v,L"Content-Type: application/json\r\n",-1L,body.data(),static_cast<DWORD>(body.size()),static_cast<DWORD>(body.size()),0))
        WinHttpReceiveResponse(req.v,nullptr);
    return true;
}
}
