/* Jig Rack -- Bluetooth mice and keyboards' battery levels, as Windows reports them.
 * Copyright (C) 2026 Jon Raiford. GPL-3.0-or-later; see LICENSE.
 *
 * Windows reads the battery level of paired Bluetooth devices (the LE Battery Service, or the hands-free profile on
 * classic devices) and keeps it as a device property, {104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2, a byte from 0 to 100,
 * on one of the device's nodes (BTHLE\..., BTHLEDevice\..., BTHENUM\...). Settings > Bluetooth & devices shows the
 * same number. A device is a mouse or a keyboard when one of the nodes in its container (all of one physical
 * device's nodes share a container ID) is in Windows' Mouse or Keyboard class; headphones, phones and the like are
 * left out. All read with the configuration manager: no WinRT, no Bluetooth API, nothing kept open.
 */
#include "jigrack.h"
#include <initguid.h>
#include <devpkey.h>
#include <cfgmgr32.h>
#pragma comment(lib, "cfgmgr32.lib")

static const DEVPROPKEY BT_BATTERY = { { 0x104ea319, 0x6ee2, 0x4701, { 0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5 } }, 2 };
static const GUID CLASS_MOUSE = { 0x4d36e96f, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };
static const GUID CLASS_KEYBOARD = { 0x4d36e96b, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };

static int node_battery(DEVINST d)
{
    DEVPROPTYPE t;
    BYTE v = 0;
    ULONG sz = sizeof v;
    if (CM_Get_DevNode_PropertyW(d, &BT_BATTERY, &t, &v, &sz, 0) == CR_SUCCESS && t == DEVPROP_TYPE_BYTE && v <= 100)
        return v;
    return -1;
}

static BOOL node_string(DEVINST d, const DEVPROPKEY *key, wchar_t *out, int cch)
{
    DEVPROPTYPE t;
    ULONG sz = (ULONG)(cch * sizeof(wchar_t));
    return CM_Get_DevNode_PropertyW(d, key, &t, (PBYTE)out, &sz, 0) == CR_SUCCESS && t == DEVPROP_TYPE_STRING && out[0];
}

static BOOL node_guid(DEVINST d, const DEVPROPKEY *key, GUID *out)
{
    DEVPROPTYPE t;
    ULONG sz = sizeof *out;
    return CM_Get_DevNode_PropertyW(d, key, &t, (PBYTE)out, &sz, 0) == CR_SUCCESS && t == DEVPROP_TYPE_GUID;
}

/* The node for the device as a whole (BTHENUM\DEV_... or BTHLE\DEV_...): the node itself or an ancestor. */
static DEVINST device_node(DEVINST d)
{
    for (int depth = 0; depth < 8; depth++) {
        wchar_t id[MAX_DEVICE_ID_LEN];
        if (CM_Get_Device_IDW(d, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) break;
        if (_wcsnicmp(id, L"BTHENUM\\DEV_", 12) == 0 || _wcsnicmp(id, L"BTHLE\\DEV_", 10) == 0) return d;
        DEVINST parent;
        if (CM_Get_Parent(&parent, d, 0) != CR_SUCCESS) break;
        d = parent;
    }
    return 0;
}

typedef struct { GUID container; int kind; } InputContainer;

int bt_list_devices(Devices *out)
{
    ZeroMemory(out, sizeof *out);
    ULONG len = 0;
    if (CM_Get_Device_ID_List_SizeW(&len, NULL, CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS || !len) return 0;
    wchar_t *ids = (wchar_t *)HeapAlloc(GetProcessHeap(), 0, len * sizeof(wchar_t));
    InputContainer *inputs = (InputContainer *)HeapAlloc(GetProcessHeap(), 0, 256 * sizeof *inputs);
    if (!ids || !inputs || CM_Get_Device_ID_ListW(NULL, ids, len, CM_GETIDLIST_FILTER_PRESENT) != CR_SUCCESS) {
        if (ids) HeapFree(GetProcessHeap(), 0, ids);
        if (inputs) HeapFree(GetProcessHeap(), 0, inputs);
        return 0;
    }
    /* Which containers hold a mouse or a keyboard. */
    int ninputs = 0;
    for (wchar_t *id = ids; *id && ninputs < 256; id += wcslen(id) + 1) {
        DEVINST d;
        GUID cls, container;
        if (CM_Locate_DevNodeW(&d, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) continue;
        if (!node_guid(d, &DEVPKEY_Device_ClassGuid, &cls)) continue;
        int kind = IsEqualGUID(&cls, &CLASS_MOUSE) ? DEV_MOUSE : IsEqualGUID(&cls, &CLASS_KEYBOARD) ? DEV_KEYBOARD : -1;
        if (kind < 0 || !node_guid(d, &DEVPKEY_Device_ContainerId, &container)) continue;
        BOOL dup = FALSE;
        for (int k = 0; k < ninputs; k++)
            if (IsEqualGUID(&inputs[k].container, &container)) { dup = TRUE; if (kind == DEV_MOUSE) inputs[k].kind = DEV_MOUSE; }
        if (!dup) { inputs[ninputs].container = container; inputs[ninputs].kind = kind; ninputs++; }
    }
    /* The Bluetooth nodes with a battery level whose device is one of those. */
    DEVINST seen[MAX_DEVICES];
    int nseen = 0;
    for (wchar_t *id = ids; *id && out->count < MAX_DEVICES; id += wcslen(id) + 1) {
        if (_wcsnicmp(id, L"BTH", 3) != 0) continue;                 /* Bluetooth-enumerated nodes only */
        DEVINST d;
        if (CM_Locate_DevNodeW(&d, id, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) continue;
        int pct = node_battery(d);
        if (pct < 0) continue;
        DEVINST dev = device_node(d);
        BOOL dup = FALSE;
        for (int k = 0; k < nseen; k++) dup |= dev && seen[k] == dev;  /* one entry per device */
        if (dup) continue;
        GUID container;
        int kind = -1;
        if (node_guid(dev ? dev : d, &DEVPKEY_Device_ContainerId, &container))
            for (int k = 0; k < ninputs; k++) if (IsEqualGUID(&inputs[k].container, &container)) kind = inputs[k].kind;
        wchar_t name[64];
        if (!node_string(dev ? dev : d, &DEVPKEY_Device_FriendlyName, name, 64) &&
            !node_string(dev ? dev : d, &DEVPKEY_Device_DeviceDesc, name, 64))
            wcscpy_s(name, 64, L"Bluetooth device");
        if (kind < 0) { trace("bluetooth: \"%ls\" %d%%: not a mouse or keyboard", name, pct); continue; }
        if (dev && nseen < MAX_DEVICES) seen[nseen++] = dev;
        DeviceStatus *f = &out->d[out->count++];
        ZeroMemory(f, sizeof *f);
        f->kind = kind;
        f->b.ok = 1;
        f->b.percent = pct;
        wcscpy_s(f->b.state, 32, L"from Windows");
        wcscpy_s(f->name, 64, name);
        wcscpy_s(f->via, 64, L"Bluetooth");
        swprintf_s(f->key, ARRAYSIZE(f->key), L"bt:%.215s", id);
    }
    HeapFree(GetProcessHeap(), 0, inputs);
    HeapFree(GetProcessHeap(), 0, ids);
    return out->count;
}
