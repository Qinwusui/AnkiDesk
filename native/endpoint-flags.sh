# Sourced by the desktop build scripts. Use a host without a scheme or path.
endpoint_flags=()
if [[ -n ${ANKIDESK_BUILD_HOST+x} || -n ${ANKIDESK_BUILD_PORT+x} ]]; then
    host=${ANKIDESK_BUILD_HOST-}
    port=${ANKIDESK_BUILD_PORT-443}
    if [[ ! $host =~ ^[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?(\.[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?)+$ || ${#host} -gt 253 ||
          ! $port =~ ^[1-9][0-9]{0,4}$ ]] || (( port > 65535 )); then
        echo 'Invalid build host or port' >&2
        exit 2
    fi
    endpoint_flags=("-DAD_ENDPOINT_HOST=\"$host\"" "-DAD_ENDPOINT_PORT=\"$port\"")
fi
