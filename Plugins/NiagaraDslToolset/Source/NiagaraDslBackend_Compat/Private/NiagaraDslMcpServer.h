#pragma once

#include "CoreMinimal.h"
#include "HttpRouteHandle.h"

class IHttpRouter;

namespace UE::GraphDsl::NiagaraDsl
{
	/**
	 * Lightweight embedded Streamable HTTP MCP server for UE 5.3-5.8.
	 * Implements the same wire protocol as UE 5.9's built-in ModelContextProtocol plugin
	 * (POST/GET/DELETE/OPTIONS on /mcp, Mcp-Session-Id, tool-search meta-tools list_toolsets /
	 * describe_toolsets / describe_tools / call_tool, and exact camelCase reflection over
	 * UNiagaraDslToolset).
	 */
	class FNiagaraDslMcpServer
	{
	public:
		static FNiagaraDslMcpServer& Get();

		void Initialize();
		void Shutdown();
		void RestartFromSettings();

		bool IsRunning() const { return bRunning; }
		int32 GetBoundPort() const { return BoundPort; }
		const FString& GetBoundPath() const { return BoundPath; }

	private:
		FNiagaraDslMcpServer() = default;

		bool StartOnPort(int32 Port, const FString& Path);
		void StopInternal();

		TSharedPtr<IHttpRouter> ActiveRouter;
		FHttpRouteHandle RouteHandle;
		TSet<FString> ActiveSessions;
		FString InstanceId;
		FString BoundPath;
		int32 BoundPort = 0;
		bool bRunning = false;
	};
}
