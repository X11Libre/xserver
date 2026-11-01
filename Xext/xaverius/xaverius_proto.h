#ifndef XAVERIUS_PROTO_H
#define XAVERIUS_PROTO_H

#include <X11/X.h>
#include <X11/Xproto.h>

typedef struct {
    CARD8 reqType;
    CARD8 data;
    CARD16 length;
    CARD8 subopcode;
    CARD8 flags;
    CARD16 reserved;
} xAveriusReq;

#define sz_xAveriusReq 8

typedef struct {
    BYTE type;
    BYTE pad1;
    CARD16 sequenceNumber;
    CARD32 length;
    CARD32 nDevices;
} xAveriusEnumeratePhysicalDevicesReply;

#define sz_xAveriusEnumeratePhysicalDevicesReply 16

typedef struct {
    XID physical_device_xid;
    CARD32 device_type;
    CARD32 vendor_id;
    CARD32 device_id;
    CARD32 api_version;
    CARD32 driver_version;
    CARD32 compute_queue_family_count;
} xAveriusPhysicalDeviceInfo;

#define sz_xAveriusPhysicalDeviceInfo 28

typedef struct {
    BYTE type;
    BYTE pad1;
    CARD16 sequenceNumber;
    CARD32 length;
    CARD32 property_id;
    CARD32 property_value;
} xAveriusGetPhysicalDevicePropertyReply;

#define sz_xAveriusGetPhysicalDevicePropertyReply 16

typedef struct {
    BYTE type;
    BYTE pad1;
    CARD16 sequenceNumber;
    CARD32 length;
    CARD32 queue_family_index;
    CARD32 queue_count;
    CARD32 flags;
} xAveriusGetPhysicalDeviceQueueFamilyPropertiesReply;

#define sz_xAveriusGetPhysicalDeviceQueueFamilyPropertiesReply 16

/* Descriptor Set Layout binding record (16 bytes, used by CreateDescriptorSetLayout) */
typedef struct {
    CARD32 binding;
    CARD32 descriptor_type;
    CARD32 descriptor_count;
    CARD32 stage_flags;
} xAveriusBindingRecord;

#define sz_xAveriusBindingRecord 16

/* Descriptor Pool size entry (8 bytes, used by CreateDescriptorPool) */
typedef struct {
    CARD32 descriptor_type;
    CARD32 descriptor_count;
} xAveriusPoolSizeEntry;

#define sz_xAveriusPoolSizeEntry 8

/* Descriptor Set allocation entry (8 bytes, used by AllocateDescriptorSets) */
typedef struct {
    XID descriptor_set_xid;
    XID descriptor_set_layout_xid;
} xAveriusDescriptorSetAllocEntry;

#define sz_xAveriusDescriptorSetAllocEntry 8

/* Descriptor Write entry (36 bytes, used by UpdateDescriptorSets) */
typedef struct {
    XID descriptor_set_xid;
    CARD32 binding;
    CARD32 array_element;
    CARD32 descriptor_type;
    XID buffer_xid;
    CARD64 buffer_offset;
    CARD64 range;
} xAveriusDescriptorWrite;

#define sz_xAveriusDescriptorWrite 36

/* Push Constant Range record (12 bytes, used by CreatePipelineLayout) */
typedef struct {
    CARD32 stage_flags;
    CARD32 offset;
    CARD32 size;
} xAveriusPushConstantRange;

#define sz_xAveriusPushConstantRange 12

#endif