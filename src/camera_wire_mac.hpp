#pragma once

#import <Foundation/Foundation.h>

#include <cmath>
#include <cstddef>
#include <errno.h>
#include <fcntl.h>
#include <filesystem>
#include <libproc.h>
#include <limits>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace camera::wire {

inline constexpr double idleSeconds = 30.;
inline constexpr double leaseInterval = 0.5;
inline constexpr double hungWorkerSeconds = 6.;
inline constexpr size_t maxControlFileBytes = 256u * 1024u;
inline constexpr size_t maxDeviceCount = 256u;
inline constexpr size_t maxStringLength = 512u;
inline constexpr int maxPlistDepth = 6;
inline constexpr size_t maxPlistEntries = 64u;

inline NSString* ns(const std::string& value) {
	NSString* result = [NSString stringWithUTF8String:value.c_str()];
	return result ?: @"";
}

inline std::string str(NSString* value) {
	const char* utf8 = [value isKindOfClass:NSString.class] ? value.UTF8String : nullptr;
	return utf8 ? utf8 : "";
}

inline NSString* path(NSString* directory, NSString* file) {
	return [directory stringByAppendingPathComponent:file];
}

inline double now() { return NSProcessInfo.processInfo.systemUptime; }

inline std::string serverName(const std::string& directory, const std::string& id) {
	NSString* folder = ns(directory);
	return "VRU Camera " + str(folder.stringByDeletingLastPathComponent.lastPathComponent) + " " + id;
}

// Opens a lock file safely without following symlinks and verifies regular file ownership.
inline int openLock(NSString* filePath) {
	const int fd = open(filePath.fileSystemRepresentation, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0) return -1;
	struct stat st {};
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != getuid()) {
		close(fd);
		return -1;
	}
	return fd;
}

// Reads a bounded, regular, user-owned property-list dictionary without following symlinks.
// Any invalid file, symlink, oversize payload or parse failure returns nil and never throws.
inline NSDictionary* read(NSString* directory, NSString* file) {
	@try {
		if (![directory isKindOfClass:NSString.class] || ![file isKindOfClass:NSString.class]) return nil;
		NSString* full = path(directory, file);
		const int fd = open(full.fileSystemRepresentation, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
		if (fd < 0) return nil;
		struct stat st {};
		if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != getuid() ||
			st.st_size < 0 || static_cast<size_t>(st.st_size) > maxControlFileBytes) {
			close(fd);
			return nil;
		}
		std::vector<unsigned char> bytes;
		bytes.reserve(static_cast<size_t>(st.st_size));
		unsigned char buf[4096];
		while (true) {
			const ssize_t n = ::read(fd, buf, sizeof(buf));
			if (n < 0) {
				if (errno == EINTR) continue;
				close(fd);
				return nil;
			}
			if (n == 0) break;
			if (bytes.size() + static_cast<size_t>(n) > maxControlFileBytes) {
				close(fd);
				return nil;
			}
			bytes.insert(bytes.end(), buf, buf + n);
		}
		close(fd);
		if (bytes.empty()) return nil;
		NSData* data = [NSData dataWithBytesNoCopy:bytes.data() length:bytes.size() freeWhenDone:NO];
		NSError* error = nil;
		id parsed = [NSPropertyListSerialization propertyListWithData:data
															  options:NSPropertyListImmutable
															   format:nullptr
																error:&error];
		if (error || ![parsed isKindOfClass:NSDictionary.class]) return nil;
		return static_cast<NSDictionary*>(parsed);
	}
	@catch (NSException*) {
		return nil;
	}
}

inline bool write(NSString* directory, NSString* file, NSDictionary* data) {
	@try {
		if (![directory isKindOfClass:NSString.class] || ![file isKindOfClass:NSString.class] ||
			![data isKindOfClass:NSDictionary.class]) return false;
		NSError* error = nil;
		NSData* encoded = [NSPropertyListSerialization dataWithPropertyList:data
																	 format:NSPropertyListBinaryFormat_v1_0
																	options:0
																	  error:&error];
		if (!encoded || error) return false;
		return [encoded writeToFile:path(directory, file) options:NSDataWritingAtomic error:nil] == YES;
	}
	@catch (NSException*) {
		return false;
	}
}

inline bool isBoolNumber(id value) {
	return [value isKindOfClass:NSNumber.class] &&
		CFGetTypeID((__bridge CFTypeRef)value) == CFBooleanGetTypeID();
}

inline bool isNumericNumber(id value) {
	return [value isKindOfClass:NSNumber.class] && !isBoolNumber(value);
}

inline bool readString(NSDictionary* d, NSString* key, std::string& out, bool required = true,
					   size_t maxLen = maxStringLength) {
	id value = d[key];
	if (!value) return !required;
	if (![value isKindOfClass:NSString.class]) return false;
	const char* utf8 = static_cast<NSString*>(value).UTF8String;
	if (!utf8) return false;
	std::string s(utf8);
	if (s.size() > maxLen) return false;
	out = std::move(s);
	return true;
}

inline bool readDouble(NSDictionary* d, NSString* key, double& out, bool required = true) {
	id value = d[key];
	if (!value) return !required;
	if (!isNumericNumber(value)) return false;
	const double v = static_cast<NSNumber*>(value).doubleValue;
	if (!std::isfinite(v)) return false;
	out = v;
	return true;
}

inline bool readInt(NSDictionary* d, NSString* key, int& out, bool required = true) {
	id value = d[key];
	if (!value) return !required;
	if (!isNumericNumber(value)) return false;
	const long long v = static_cast<NSNumber*>(value).longLongValue;
	if (v < std::numeric_limits<int>::min() || v > std::numeric_limits<int>::max()) return false;
	out = static_cast<int>(v);
	return true;
}

inline bool readBool(NSDictionary* d, NSString* key, bool& out, bool required = true) {
	id value = d[key];
	if (!value) return !required;
	if (![value isKindOfClass:NSNumber.class]) return false;
	out = static_cast<NSNumber*>(value).boolValue == YES;
	return true;
}

// Filters an arbitrary NSDictionary tree (such as RLSyphon's serverDescription, which may
// include an NSImage icon) down to strictly property-list-safe values.
inline id sanitizePlist(id obj, int depth = 0) {
	if (!obj || depth > maxPlistDepth) return nil;
	if ([obj isKindOfClass:NSString.class]) {
		const char* utf8 = static_cast<NSString*>(obj).UTF8String;
		return (utf8 && std::strlen(utf8) <= maxStringLength) ? obj : nil;
	}
	if ([obj isKindOfClass:NSNumber.class] || [obj isKindOfClass:NSDate.class]) {
		return obj;
	}
	if ([obj isKindOfClass:NSData.class]) {
		return static_cast<NSData*>(obj).length <= maxControlFileBytes ? obj : nil;
	}
	if ([obj isKindOfClass:NSArray.class]) {
		NSArray* arr = static_cast<NSArray*>(obj);
		if (arr.count > maxPlistEntries) return nil;
		NSMutableArray* out = [NSMutableArray arrayWithCapacity:arr.count];
		for (id item in arr) {
			id clean = sanitizePlist(item, depth + 1);
			if (clean) [out addObject:clean];
		}
		return out;
	}
	if ([obj isKindOfClass:NSDictionary.class]) {
		NSDictionary* dict = static_cast<NSDictionary*>(obj);
		if (dict.count > maxPlistEntries) return nil;
		NSMutableDictionary* out = [NSMutableDictionary dictionaryWithCapacity:dict.count];
		for (id key in dict) {
			if (![key isKindOfClass:NSString.class]) continue;
			const char* utf8 = static_cast<NSString*>(key).UTF8String;
			if (!utf8 || std::strlen(utf8) > maxStringLength) continue;
			id clean = sanitizePlist(dict[key], depth + 1);
			if (clean) out[key] = clean;
		}
		return out;
	}
	return nil;
}

inline bool validatePlistTree(id obj, int depth, size_t& nodes) {
	if (!obj || depth > maxPlistDepth || nodes == 0) return false;
	--nodes;
	if ([obj isKindOfClass:NSString.class]) {
		const char* utf8 = static_cast<NSString*>(obj).UTF8String;
		return utf8 != nullptr && std::strlen(utf8) <= maxStringLength;
	}
	if ([obj isKindOfClass:NSNumber.class] || [obj isKindOfClass:NSDate.class]) return true;
	if ([obj isKindOfClass:NSData.class]) return static_cast<NSData*>(obj).length <= 16384u;
	if ([obj isKindOfClass:NSArray.class]) {
		NSArray* arr = static_cast<NSArray*>(obj);
		if (arr.count > maxPlistEntries) return false;
		for (id item in arr) {
			if (!validatePlistTree(item, depth + 1, nodes)) return false;
		}
		return true;
	}
	if ([obj isKindOfClass:NSDictionary.class]) {
		NSDictionary* dict = static_cast<NSDictionary*>(obj);
		if (dict.count > maxPlistEntries) return false;
		for (id key in dict) {
			if (![key isKindOfClass:NSString.class]) return false;
			const char* utf8 = static_cast<NSString*>(key).UTF8String;
			if (!utf8 || std::strlen(utf8) > maxStringLength) return false;
			if (!validatePlistTree(dict[key], depth + 1, nodes)) return false;
		}
		return true;
	}
	return false;
}

inline bool encodePlist(NSDictionary* dict, std::vector<unsigned char>& out) {
	@try {
		if (![dict isKindOfClass:NSDictionary.class]) return false;
		NSError* error = nil;
		NSData* data = [NSPropertyListSerialization dataWithPropertyList:dict
																  format:NSPropertyListBinaryFormat_v1_0
																 options:0
																   error:&error];
		if (!data || error || data.length == 0 || data.length > maxControlFileBytes) return false;
		const auto* bytes = static_cast<const unsigned char*>(data.bytes);
		out.assign(bytes, bytes + data.length);
		return true;
	}
	@catch (NSException*) {
		return false;
	}
}

// Verifies that `pid` currently refers to the executable inside `appBundlePath`.
inline bool pidMatchesHelper(pid_t pid, const std::string& appBundlePath) {
	if (pid <= 1 || appBundlePath.empty()) return false;
	char actualBuf[PROC_PIDPATHINFO_MAXSIZE] {};
	if (proc_pidpath(pid, actualBuf, sizeof(actualBuf)) <= 0) return false;
	std::error_code ec1, ec2;
	const auto actual = std::filesystem::weakly_canonical(actualBuf, ec1);
	const auto expected = std::filesystem::weakly_canonical(
		std::filesystem::path(appBundlePath) / "Contents/MacOS/VRU Camera", ec2);
	if (ec1 || ec2) return std::string(actualBuf) == (appBundlePath + "/Contents/MacOS/VRU Camera");
	return actual == expected;
}

} // namespace camera::wire
