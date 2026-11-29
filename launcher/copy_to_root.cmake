# cmake -DSRC=<built launcher> -DDST=<folder with PLAY_RAIDOU.bat> -P copy_to_root.cmake
# A launcher that is open locks its exe: then say so and let the build succeed (the next build copies it).
file(COPY_FILE "${SRC}" "${DST}/RaidouLauncher.exe" RESULT r ONLY_IF_DIFFERENT)
if(r)
    message(WARNING "RaidouLauncher.exe was not copied next to PLAY_RAIDOU.bat (${r}); close the launcher and build again.")
endif()
