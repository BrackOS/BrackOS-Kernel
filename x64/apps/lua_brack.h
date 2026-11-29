/* Settings for building Lua on BrackOS. Included before luaconf.h with -include (see the Makefile),
 * so the Lua sources under third_party/ stay exactly as released. */
#ifndef LUA_BRACK_H
#define LUA_BRACK_H
/* Where require() looks for Lua modules. There are no C modules: dynamic loading does not exist. */
#define LUA_PATH_DEFAULT  "/lib/lua/?.lua;/lib/lua/?/init.lua;./?.lua;./?/init.lua"
#define LUA_CPATH_DEFAULT ""
#endif
