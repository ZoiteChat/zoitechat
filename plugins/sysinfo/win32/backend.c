/*
 * Modern Windows SysInfo backend for ZoiteChat.
 *
 * Avoids WMI in the plugin hot path and uses native Win32/DXGI APIs.
 */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#elif _WIN32_WINNT < 0x0601
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <winsock2.h>
#include <windows.h>
#include <winternl.h>
#include <dxgi.h>
#include <iphlpapi.h>
#include <ipifcons.h>
#include <mmsystem.h>
#include <winioctl.h>

#ifdef _MSC_VER
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "winmm.lib")
#endif
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "../format.h"
#include "../sysinfo-backend.h"

#define SYSINFO_SEP " \xC2\xB7 "

typedef struct
{
	char *os;
	char *cpu;
	char *gpu;
	char *sound;
} WinStaticSnapshot;

/* Sysinfo callbacks and plugin teardown run on the client thread. */
static WinStaticSnapshot snapshot;
static gboolean os_initialized;
static gboolean cpu_initialized;
static gboolean gpu_initialized;
static gboolean sound_initialized;

void
sysinfo_backend_reset_cache (void)
{
	g_clear_pointer (&snapshot.os, g_free);
	g_clear_pointer (&snapshot.cpu, g_free);
	g_clear_pointer (&snapshot.gpu, g_free);
	g_clear_pointer (&snapshot.sound, g_free);
	os_initialized = FALSE;
	cpu_initialized = FALSE;
	gpu_initialized = FALSE;
	sound_initialized = FALSE;
}

static char *wide_to_utf8 (const WCHAR *value);
static char *read_registry_string (HKEY root, const WCHAR *subkey, const WCHAR *value_name);
static gboolean read_registry_dword (HKEY root, const WCHAR *subkey, const WCHAR *value_name, DWORD *value);
static const char *get_native_arch (void);
static DWORD get_windows_build_number (void);
static char *build_os_string (void);
static DWORD count_physical_cores (void);
static char *build_cpu_string (void);
static char *build_gpu_string (void);
static char *build_sound_string (void);
static void ensure_os_snapshot (void);
static void ensure_cpu_snapshot (void);
static void ensure_gpu_snapshot (void);
static void ensure_sound_snapshot (void);
#define format_usage sysinfo_format_usage
#define join_ptr_array sysinfo_join_ptr_array
#define ptr_array_add_unique(items, value) sysinfo_ptr_array_add_unique ((items), (value), TRUE)
static gboolean adapter_looks_virtual (const char *name);

static char *
wide_to_utf8 (const WCHAR *value)
{
	if (!value || value[0] == L'\0')
	{
		return NULL;
	}

	return g_utf16_to_utf8 ((const gunichar2 *) value, -1, NULL, NULL, NULL);
}

static char *
read_registry_string (HKEY root, const WCHAR *subkey, const WCHAR *value_name)
{
	HKEY key;
	DWORD type = 0;
	DWORD size = 0;
	WCHAR *buffer;
	char *result = NULL;
	LONG status;

	status = RegOpenKeyExW (root, subkey, 0, KEY_READ | KEY_WOW64_64KEY, &key);
	if (status != ERROR_SUCCESS)
	{
		return NULL;
	}

	status = RegQueryValueExW (key, value_name, NULL, &type, NULL, &size);
	if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || size < sizeof (WCHAR))
	{
		RegCloseKey (key);
		return NULL;
	}

	buffer = g_malloc0 ((gsize) size + sizeof (WCHAR));
	status = RegQueryValueExW (key, value_name, NULL, &type, (LPBYTE) buffer, &size);
	if (status == ERROR_SUCCESS)
	{
		result = wide_to_utf8 (buffer);
		if (result)
		{
			g_strstrip (result);
		}
	}

	g_free (buffer);
	RegCloseKey (key);
	return result;
}

static gboolean
read_registry_dword (HKEY root, const WCHAR *subkey, const WCHAR *value_name, DWORD *value)
{
	HKEY key;
	DWORD type = 0;
	DWORD size = sizeof (*value);
	LONG status;

	status = RegOpenKeyExW (root, subkey, 0, KEY_READ | KEY_WOW64_64KEY, &key);
	if (status != ERROR_SUCCESS)
	{
		return FALSE;
	}

	status = RegQueryValueExW (key, value_name, NULL, &type, (LPBYTE) value, &size);
	RegCloseKey (key);
	return status == ERROR_SUCCESS && type == REG_DWORD;
}

static const char *
get_native_arch (void)
{
	SYSTEM_INFO info;

	GetNativeSystemInfo (&info);
	switch (info.wProcessorArchitecture)
	{
	case PROCESSOR_ARCHITECTURE_AMD64:
		return "x64";
	case PROCESSOR_ARCHITECTURE_ARM64:
		return "ARM64";
	case PROCESSOR_ARCHITECTURE_INTEL:
		return "x86";
	default:
		return "unknown-arch";
	}
}

static DWORD
get_windows_build_number (void)
{
	typedef LONG (WINAPI *RtlGetVersionFn) (PRTL_OSVERSIONINFOW);
	HMODULE ntdll;
	RtlGetVersionFn rtl_get_version;
	RTL_OSVERSIONINFOW version;
	DWORD build = 0;

	ntdll = GetModuleHandleW (L"ntdll.dll");
	if (ntdll)
	{
		rtl_get_version = (RtlGetVersionFn) GetProcAddress (ntdll, "RtlGetVersion");
		if (rtl_get_version)
		{
			ZeroMemory (&version, sizeof (version));
			version.dwOSVersionInfoSize = sizeof (version);
			if (rtl_get_version (&version) == 0)
			{
				build = version.dwBuildNumber;
			}
		}
	}

	return build;
}

static char *
build_os_string (void)
{
	static const WCHAR current_version_key[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
	char *product;
	char *display_version;
	char *registry_build;
	char *fixed_product = NULL;
	char *result;
	DWORD ubr = 0;
	DWORD build;
	guint64 parsed_build = 0;

	product = read_registry_string (HKEY_LOCAL_MACHINE, current_version_key, L"ProductName");
	display_version = read_registry_string (HKEY_LOCAL_MACHINE, current_version_key, L"DisplayVersion");
	registry_build = read_registry_string (HKEY_LOCAL_MACHINE, current_version_key, L"CurrentBuildNumber");
	read_registry_dword (HKEY_LOCAL_MACHINE, current_version_key, L"UBR", &ubr);

	build = get_windows_build_number ();
	if (registry_build)
	{
		parsed_build = g_ascii_strtoull (registry_build, NULL, 10);
		if (parsed_build != 0)
		{
			build = (DWORD) parsed_build;
		}
	}

	if (!product)
	{
		product = g_strdup (build >= 22000 ? "Windows 11" : "Windows");
	}
	else if (build >= 22000 && g_str_has_prefix (product, "Windows 10"))
	{
		fixed_product = g_strdup_printf ("Windows 11%s", product + strlen ("Windows 10"));
		g_free (product);
		product = fixed_product;
	}

	if (display_version && build != 0)
	{
		result = g_strdup_printf ("%s %s" SYSINFO_SEP "build %lu.%lu" SYSINFO_SEP "%s",
			product, display_version, (unsigned long) build, (unsigned long) ubr, get_native_arch ());
	}
	else if (build != 0)
	{
		result = g_strdup_printf ("%s" SYSINFO_SEP "build %lu.%lu" SYSINFO_SEP "%s",
			product, (unsigned long) build, (unsigned long) ubr, get_native_arch ());
	}
	else
	{
		result = g_strdup_printf ("%s" SYSINFO_SEP "%s", product, get_native_arch ());
	}

	g_free (product);
	g_free (display_version);
	g_free (registry_build);
	return result;
}

static DWORD
count_physical_cores (void)
{
	DWORD length = 0;
	PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX buffer;
	BYTE *cursor;
	BYTE *end;
	DWORD cores = 0;

	GetLogicalProcessorInformationEx (RelationProcessorCore, NULL, &length);
	if (GetLastError () != ERROR_INSUFFICIENT_BUFFER || length == 0)
	{
		return 0;
	}

	buffer = g_malloc0 (length);
	if (!GetLogicalProcessorInformationEx (RelationProcessorCore, buffer, &length))
	{
		g_free (buffer);
		return 0;
	}

	cursor = (BYTE *) buffer;
	end = cursor + length;
	while (cursor < end)
	{
		PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX info = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX) cursor;

		if (info->Size == 0)
		{
			break;
		}
		if (info->Relationship == RelationProcessorCore)
		{
			cores++;
		}
		cursor += info->Size;
	}

	g_free (buffer);
	return cores;
}

static char *
build_cpu_string (void)
{
	static const WCHAR cpu_key[] = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
	char *name;
	DWORD cores;
	DWORD threads;
	SYSTEM_INFO info;
	char *result;

	name = read_registry_string (HKEY_LOCAL_MACHINE, cpu_key, L"ProcessorNameString");
	if (!name)
	{
		name = g_strdup ("Unknown CPU");
	}

	cores = count_physical_cores ();
	threads = GetActiveProcessorCount (ALL_PROCESSOR_GROUPS);
	if (threads == 0)
	{
		GetNativeSystemInfo (&info);
		threads = info.dwNumberOfProcessors;
	}
	if (cores != 0)
	{
		result = g_strdup_printf ("%s" SYSINFO_SEP "%luC/%luT",
			name, (unsigned long) cores, (unsigned long) threads);
	}
	else
	{
		/* Logical processor count cannot establish the physical core count. */
		result = g_strdup_printf ("%s" SYSINFO_SEP "%luT", name, (unsigned long) threads);
	}
	g_free (name);
	return result;
}

static char *
build_gpu_string (void)
{
	IDXGIFactory1 *factory = NULL;
	GPtrArray *adapters;
	UINT index;
	HRESULT hr;
	char *result;

	hr = CreateDXGIFactory1 (&IID_IDXGIFactory1, (void **) &factory);
	if (FAILED (hr) || !factory)
	{
		return NULL;
	}

	adapters = g_ptr_array_new_with_free_func (g_free);
	for (index = 0; ; index++)
	{
		IDXGIAdapter1 *adapter = NULL;
		DXGI_ADAPTER_DESC1 desc;
		char *name;
		char *label;

		hr = factory->lpVtbl->EnumAdapters1 (factory, index, &adapter);
		if (hr == DXGI_ERROR_NOT_FOUND)
		{
			break;
		}
		if (FAILED (hr) || !adapter)
		{
			/* A failed enumeration is not another adapter. Retrying every
			 * index can freeze the client indefinitely after a device error. */
			break;
		}

		ZeroMemory (&desc, sizeof (desc));
		hr = adapter->lpVtbl->GetDesc1 (adapter, &desc);
		adapter->lpVtbl->Release (adapter);
		if (FAILED (hr) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
		{
			continue;
		}

		name = wide_to_utf8 (desc.Description);
		if (!name)
		{
			continue;
		}
		g_strstrip (name);

		if ((guint64) desc.DedicatedVideoMemory >= (512ULL * 1024ULL * 1024ULL))
		{
			char *vram = g_format_size_full ((guint64) desc.DedicatedVideoMemory, G_FORMAT_SIZE_IEC_UNITS);
			label = g_strdup_printf ("%s (%s VRAM)", name, vram);
			g_free (vram);
		}
		else
		{
			label = g_strdup (name);
		}

		ptr_array_add_unique (adapters, label);
		g_free (label);
		g_free (name);
	}

	factory->lpVtbl->Release (factory);
	result = join_ptr_array (adapters, ", ");
	g_ptr_array_free (adapters, TRUE);
	return result;
}

static char *
build_sound_string (void)
{
	UINT count;
	UINT i;
	GPtrArray *devices;
	char *result;

	count = waveOutGetNumDevs ();
	if (count == 0)
	{
		return NULL;
	}

	devices = g_ptr_array_new_with_free_func (g_free);
	for (i = 0; i < count; i++)
	{
		WAVEOUTCAPSW caps;
		char *name;

		ZeroMemory (&caps, sizeof (caps));
		if (waveOutGetDevCapsW ((UINT_PTR) i, &caps, sizeof (caps)) != MMSYSERR_NOERROR)
		{
			continue;
		}

		name = wide_to_utf8 (caps.szPname);
		if (name)
		{
			g_strstrip (name);
			ptr_array_add_unique (devices, name);
			g_free (name);
		}
	}

	result = join_ptr_array (devices, ", ");
	g_ptr_array_free (devices, TRUE);
	return result;
}

static void
ensure_os_snapshot (void)
{
	if (!os_initialized)
	{
		snapshot.os = build_os_string ();
		os_initialized = TRUE;
	}
}

static void
ensure_cpu_snapshot (void)
{
	if (!cpu_initialized)
	{
		snapshot.cpu = build_cpu_string ();
		cpu_initialized = TRUE;
	}
}

static void
ensure_gpu_snapshot (void)
{
	if (!gpu_initialized)
	{
		snapshot.gpu = build_gpu_string ();
		gpu_initialized = TRUE;
	}
}

static void
ensure_sound_snapshot (void)
{
	if (!sound_initialized)
	{
		snapshot.sound = build_sound_string ();
		sound_initialized = TRUE;
	}
}

char *
sysinfo_backend_get_os (void)
{
	ensure_os_snapshot ();
	return g_strdup (snapshot.os);
}

char *
sysinfo_backend_get_cpu (void)
{
	static const WCHAR cpu_key[] = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
	DWORD mhz = 0;
	ensure_cpu_snapshot ();
	if (!snapshot.cpu)
		return NULL;
	/* The registry's reported MHz is not a guaranteed live or turbo clock. */
	if (read_registry_dword (HKEY_LOCAL_MACHINE, cpu_key, L"~MHz", &mhz) && mhz && mhz <= 100000)
	{
		if (mhz >= 1000)
			return g_strdup_printf ("%s" SYSINFO_SEP "reported %.2f GHz", snapshot.cpu, (double) mhz / 1000.0);
		return g_strdup_printf ("%s" SYSINFO_SEP "reported %lu MHz", snapshot.cpu, (unsigned long) mhz);
	}
	return g_strdup (snapshot.cpu);
}

char *
sysinfo_backend_get_gpu (void)
{
	ensure_gpu_snapshot ();
	return g_strdup (snapshot.gpu);
}

char *
sysinfo_backend_get_sound (void)
{
	ensure_sound_snapshot ();
	return g_strdup (snapshot.sound);
}

char *
sysinfo_backend_get_chipset (void)
{
	return NULL;
}

char *
sysinfo_backend_get_memory (void)
{
	MEMORYSTATUSEX memory;

	ZeroMemory (&memory, sizeof (memory));
	memory.dwLength = sizeof (memory);
	if (!GlobalMemoryStatusEx (&memory))
	{
		return NULL;
	}

	return format_usage ((guint64) memory.ullTotalPhys, (guint64) memory.ullAvailPhys);
}

static gboolean
get_boot_disk_number (DWORD *number)
{
	WCHAR windows_dir[MAX_PATH];
	WCHAR volume_path[MAX_PATH];
	WCHAR volume_name[MAX_PATH];
	UINT length;
	HANDLE volume;
	VOLUME_DISK_EXTENTS extents;
	DWORD returned;
	gboolean valid = FALSE;

	/* Windows calls the volume containing Windows the boot volume. Resolve
	 * it to a volume GUID instead of assuming Windows is installed on C:. */
	length = GetWindowsDirectoryW (windows_dir, G_N_ELEMENTS (windows_dir));
	if (!length || length >= G_N_ELEMENTS (windows_dir) ||
		!GetVolumePathNameW (windows_dir, volume_path, G_N_ELEMENTS (volume_path)) ||
		GetDriveTypeW (volume_path) != DRIVE_FIXED ||
		!GetVolumeNameForVolumeMountPointW (volume_path, volume_name, G_N_ELEMENTS (volume_name)))
		return FALSE;
	length = lstrlenW (volume_name);
	if (!length || volume_name[length - 1] != L'\\')
		return FALSE;
	volume_name[length - 1] = L'\0';
	volume = CreateFileW (volume_name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
		NULL, OPEN_EXISTING, 0, NULL);
	if (volume == INVALID_HANDLE_VALUE)
		return FALSE;
	/* Refuse spanned volumes rather than choosing an arbitrary disk. */
	if (DeviceIoControl (volume, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0,
		&extents, sizeof (extents), &returned, NULL) && returned >= sizeof (extents) &&
		extents.NumberOfDiskExtents == 1)
	{
		*number = extents.Extents[0].DiskNumber;
		valid = TRUE;
	}
	CloseHandle (volume);
	return valid;
}

char *
sysinfo_backend_get_disk (void)
{
	DWORD number, returned, previous_mode = 0;
	BOOL error_mode_changed;
	DISK_GEOMETRY_EX geometry;
	HANDLE disk;
	char *path, *result = NULL;

	error_mode_changed = SetThreadErrorMode (GetThreadErrorMode () | SEM_FAILCRITICALERRORS, &previous_mode);
	if (get_boot_disk_number (&number))
	{
		/* The PhysicalDrive handle describes the complete disk, not a
		 * partition or filesystem. Request metadata access only. */
		path = g_strdup_printf ("\\\\.\\PhysicalDrive%lu", (unsigned long) number);
		disk = CreateFileA (path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
			NULL, OPEN_EXISTING, 0, NULL);
		g_free (path);
		if (disk != INVALID_HANDLE_VALUE)
		{
			if (DeviceIoControl (disk, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0,
				&geometry, sizeof (geometry), &returned, NULL) &&
				returned >= FIELD_OFFSET (DISK_GEOMETRY_EX, Data) && geometry.DiskSize.QuadPart > 0)
				result = g_format_size ((guint64) geometry.DiskSize.QuadPart);
			CloseHandle (disk);
		}
	}
	if (error_mode_changed)
		SetThreadErrorMode (previous_mode, NULL);
	return result;
}

char *
sysinfo_backend_get_uptime (void)
{
	return sysinfo_format_uptime ((gint64) (GetTickCount64 () / 1000ULL));
}

static gboolean
adapter_looks_virtual (const char *name)
{
	char *lower;
	gboolean result;

	if (!name)
	{
		return FALSE;
	}

	lower = g_ascii_strdown (name, -1);
	result = strstr (lower, "virtual") != NULL ||
		strstr (lower, "hyper-v") != NULL ||
		strstr (lower, "vmware") != NULL ||
		strstr (lower, "virtualbox") != NULL ||
		strstr (lower, "tap-windows") != NULL ||
		strstr (lower, "wireguard") != NULL ||
		strstr (lower, "vpn") != NULL;
	g_free (lower);
	return result;
}

char *
sysinfo_backend_get_network (void)
{
	ULONG size = 16 * 1024;
	ULONG status;
	IP_ADAPTER_ADDRESSES *addresses;
	IP_ADAPTER_ADDRESSES *adapter;
	GPtrArray *physical;
	GPtrArray *fallback;
	GPtrArray *selected;
	char *result;

	addresses = g_malloc0 (size);
	status = GetAdaptersAddresses (AF_UNSPEC,
		GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
		NULL, addresses, &size);
	if (status == ERROR_BUFFER_OVERFLOW)
	{
		g_free (addresses);
		addresses = g_malloc0 (size);
		status = GetAdaptersAddresses (AF_UNSPEC,
			GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
			NULL, addresses, &size);
	}
	if (status != NO_ERROR)
	{
		g_free (addresses);
		return NULL;
	}

	physical = g_ptr_array_new_with_free_func (g_free);
	fallback = g_ptr_array_new_with_free_func (g_free);
	for (adapter = addresses; adapter != NULL; adapter = adapter->Next)
	{
		char *description;
		char *friendly;
		const char *name;
		const char *type;
		char *label;

		if (adapter->OperStatus != IfOperStatusUp || adapter->PhysicalAddressLength == 0)
		{
			continue;
		}
		if (adapter->IfType != IF_TYPE_ETHERNET_CSMACD && adapter->IfType != IF_TYPE_IEEE80211)
		{
			continue;
		}

		description = wide_to_utf8 (adapter->Description);
		friendly = wide_to_utf8 (adapter->FriendlyName);
		name = description && description[0] ? description : friendly;
		if (!name)
		{
			g_free (description);
			g_free (friendly);
			continue;
		}

		type = adapter->IfType == IF_TYPE_IEEE80211 ? "Wi-Fi" : "Ethernet";
		label = g_strdup_printf ("%s: %s", type, name);
		ptr_array_add_unique (fallback, label);
		if (!adapter_looks_virtual (name))
		{
			ptr_array_add_unique (physical, label);
		}

		g_free (label);
		g_free (description);
		g_free (friendly);
	}
	g_free (addresses);

	selected = physical->len != 0 ? physical : fallback;
	result = join_ptr_array (selected, ", ");
	g_ptr_array_free (physical, TRUE);
	g_ptr_array_free (fallback, TRUE);
	return result;
}

char *
sysinfo_backend_get_ui (void)
{
#if defined(USE_GTK_FRONTEND)
	return g_strdup ("Windows / GTK3");
#else
	return g_strdup ("Windows");
#endif
}
