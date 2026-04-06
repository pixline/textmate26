#ifndef COMPAT_H_RD1Z6YZA
#define COMPAT_H_RD1Z6YZA

#include <sys/sysctl.h>
#include <cstdio>

namespace oak
{
	inline void os_version (size_t& major, size_t& minor, size_t& patch)
	{
		char str[256];
		size_t size = sizeof(str);
		int m = 0, n = 0, p = 0;
		if(sysctlbyname("kern.osproductversion", str, &size, nullptr, 0) == 0)
			sscanf(str, "%d.%d.%d", &m, &n, &p);
		major = m; minor = n; patch = p;
	}

	inline size_t os_major () { size_t m, n, p; os_version(m, n, p); return m; }
	inline size_t os_minor () { size_t m, n, p; os_version(m, n, p); return n; }
	inline size_t os_patch () { size_t m, n, p; os_version(m, n, p); return p; }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
	inline OSStatus execute_with_privileges (AuthorizationRef authorization, std::string const& pathToTool, AuthorizationFlags options, char* const* arguments, FILE** communicationsPipe)
	{
		return AuthorizationExecuteWithPrivileges(authorization, pathToTool.c_str(), options, arguments, communicationsPipe);
	}
#pragma clang diagnostic pop
} /* oak */

#endif /* end of include guard: COMPAT_H_RD1Z6YZA */
