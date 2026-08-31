#pragma once

extern "C" {
	extern int (WINAPI* Real_connect)(SOCKET s, const sockaddr* name, int namelen);

	extern int (WINAPI* Real_closesocket)(SOCKET s);

	extern int (WSAAPI* Real_WSAEventSelect)(SOCKET s, WSAEVENT hEventObject, long lNetworkEvents);

	extern int (WSAAPI* Real_ioctlsocket)(SOCKET s, long cmd, u_long* argp);
}


void InitHooks();
void DestroyHooks();
