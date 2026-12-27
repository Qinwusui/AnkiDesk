#pragma once
// Both the Agent and the TURN/TLS worker must pin the same build-time origin.
// A public checkout never points at a live service. Do not commit local overrides.
#ifndef AD_ENDPOINT_HOST
#define AD_ENDPOINT_HOST "example.invalid"
#endif
#ifndef AD_ENDPOINT_PORT
#define AD_ENDPOINT_PORT "8443"
#endif
#define AD_ENDPOINT_ORIGIN "https://" AD_ENDPOINT_HOST ":" AD_ENDPOINT_PORT
