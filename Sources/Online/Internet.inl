// Callbacks share the serial queue in Transport.mm.
const std::string server = env("ITACHI_SERVER_IP");
const std::string fingerprint = env("ITACHI_CERT_SHA256");
std::array<uint8_t, 8> routeID;
std::array<uint8_t, 32> routeKey;
uint64_t counter = 0;
std::string incoming;
dispatch_source_t keepAlive;
Clock::time_point lastRelay;
bool matched = false;
template <size_t N> bool decode(NSString* string, std::array<uint8_t, N>& out) {
    if (![string isKindOfClass:NSString.class] || string.length != 2 * N)
        return false;
    auto digit = [](char c) {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    auto p = string.UTF8String;
    if (strlen(p) != 2 * N)
        return false;
    for (unsigned i = 0; i < N; ++i) {
        int hi = digit(p[2 * i]), lo = digit(p[2 * i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out[i] = uint8_t(hi * 16 + lo);
    }
    return true;
}
NSString* tokenFor(NSString* name) {
    NSDictionary* base = @{
        (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService : @"local.melvine.duel.v1",
        (__bridge id)kSecAttrAccount : name.lowercaseString
    };
    NSMutableDictionary* query = [base mutableCopy];
    query[(__bridge id)kSecReturnData] = @YES;
    CFTypeRef found = nullptr;
    auto code = SecItemCopyMatching((__bridge CFDictionaryRef)query, &found);
    if (code == errSecSuccess) {
        NSData* bytes = CFBridgingRelease(found);
        if (bytes.length != 32)
            return nil;
        return @(hex(bytes.bytes, bytes.length).c_str());
    }
    if (code != errSecItemNotFound)
        return nil;
    uint8_t bytes[32];
    if (SecRandomCopyBytes(kSecRandomDefault, sizeof bytes, bytes) != errSecSuccess)
        return nil;
    NSMutableDictionary* item = [base mutableCopy];
    item[(__bridge id)kSecValueData] = [NSData dataWithBytes:bytes length:sizeof bytes];
    item[(__bridge id)kSecAttrLabel] = [@"Melvine · " stringByAppendingString:name];
    if (SecItemAdd((__bridge CFDictionaryRef)item, nullptr) != errSecSuccess)
        return nil;
    return @(hex(bytes, sizeof bytes).c_str());
}
nw_connection_t channel(const char* host, const char* port, nw_endpoint_t local) {
    auto params =
        nw_parameters_create_secure_udp(NW_PARAMETERS_DISABLE_PROTOCOL, NW_PARAMETERS_DEFAULT_CONFIGURATION);
    nw_parameters_set_reuse_local_address(params, true);
    if (local)
        nw_parameters_set_local_endpoint(params, local);
    return nw_connection_create(nw_endpoint_create_host(host, port), params);
}
void sendInternet(const Wire& w) {
    auto now = Clock::now();
    if (directPeer)
        writeBytes(directPeer, &w, sizeof w);
    if (!relay)
        return;
    // Keep the relay mapping alive in case the direct path drops.
    if (directPeer && now - acknowledged < std::chrono::milliseconds(125) &&
        now - directSeen < std::chrono::milliseconds(90) && now - lastRelay < std::chrono::seconds(1) &&
        !(w.packet.flags & Leave))
        return;
    lastRelay = now;
    uint8_t buf[160], mac[32];
    memcpy(buf, routeID.data(), 8);
    ++counter;
    memcpy(buf + 8, &counter, 8);
    memcpy(buf + 16, &w, sizeof w);
    CCHmac(kCCHmacAlgSHA256, routeKey.data(), routeKey.size(), buf, 144, mac);
    memcpy(buf + 144, mac, 16);
    writeBytes(relay, buf, sizeof buf);
}
void event(NSDictionary* d) {
    NSString* type = d[@"event"];
    if ([type isEqual:@"error"])
        return error([d[@"message"] UTF8String]);
    if ([type isEqual:@"room"]) {
        paired(-1, [d[@"code"] UTF8String]);
    } else if ([type isEqual:@"waiting"]) {
        paired(-1, "");
    } else if ([type isEqual:@"match"] && !matched) {
        if (!decode(d[@"route"], routeID) || !decode(d[@"key"], routeKey) ||
            !setKey([d[@"secret"] UTF8String]))
            return error("Session non valide");
        matched = true;
        relay = channel(server.c_str(), "39763", nil);
        beginUDP(relay, false, false);
        paired([d[@"side"] intValue], "");
    } else if ([type isEqual:@"endpoint"] && relay && !getenv("MELVINE_RELAY_ONLY")) {
        auto path = nw_connection_copy_current_path(relay);
        if (!path)
            return;
        auto local = nw_path_copy_effective_local_endpoint(path);
        if (!local)
            return;
        if (directPeer)
            nw_connection_cancel(directPeer);
        directPeer = channel([d[@"ip"] UTF8String], [[d[@"port"] stringValue] UTF8String], local);
        beginUDP(directPeer, false, true);
    }
}
void readControl() {
    nw_connection_receive(
        control, 1, 4096, ^(dispatch_data_t data, nw_content_context_t, bool done, nw_error_t e) {
            if (stopped)
                return;
            if (data) {
                const void* buf = nullptr;
                size_t n = 0;
                auto mapped = dispatch_data_create_map(data, &buf, &n);
                incoming.append((const char*)buf, n);
                (void)mapped;
                if (incoming.size() > 8192)
                    return error("Réponse trop longue");
                size_t end;
                while ((end = incoming.find('\n')) != std::string::npos) {
                    NSData* json = [NSData dataWithBytes:incoming.data() length:end];
                    incoming.erase(0, end + 1);
                    id d = [NSJSONSerialization JSONObjectWithData:json options:0 error:nil];
                    if (![d isKindOfClass:NSDictionary.class])
                        return error("Réponse non valide");
                    event(d);
                }
            }
            if (done || e)
                return error("Salon fermé");
            readControl();
        });
}
void beginInternet() {
    in_addr address{};
    if (inet_pton(AF_INET, server.c_str(), &address) != 1 || fingerprint.size() != 64 ||
        fingerprint.find_first_not_of("0123456789abcdef") != std::string::npos)
        return error("Serveur non configuré.");
    NSString* name = @(env("MELVINE_NAME").c_str());
    if (!name || name.length < 3 || name.length > 15)
        return error("Choisissez un pseudo de 3 à 15 caractères");
    NSString* token = tokenFor(name);
    if (!token)
        return error("Trousseau indisponible");
    NSDictionary* info = @{
        @"mode" : @(mode.c_str()),
        @"build" : @(identity.c_str()),
        @"name" : name,
        @"token" : token,
        @"code" : @(env("MELVINE_INVITE").c_str())
    };
    NSMutableData* hello = [[NSJSONSerialization dataWithJSONObject:info options:0 error:nil] mutableCopy];
    [hello appendBytes:"\n" length:1];
    auto params = nw_parameters_create_secure_tcp(
        ^(nw_protocol_options_t options) {
            auto tls = nw_tls_copy_sec_protocol_options(options);
            sec_protocol_options_set_min_tls_protocol_version(tls, tls_protocol_version_TLSv13);
            sec_protocol_options_set_verify_block(
                tls,
                ^(sec_protocol_metadata_t, sec_trust_t value, sec_protocol_verify_complete_t finish) {
                    SecTrustRef trust = sec_trust_copy_ref(value);
                    NSArray* certs = CFBridgingRelease(SecTrustCopyCertificateChain(trust));
                    bool ok = false;
                    if (certs.count) {
                        SecCertificateRef leaf = (__bridge SecCertificateRef)certs.firstObject;
                        NSData* der = CFBridgingRelease(SecCertificateCopyData(leaf));
                        uint8_t sha[32];
                        CC_SHA256(der.bytes, CC_LONG(der.length), sha);
                        if (hex(sha, sizeof sha) == fingerprint) {
                            SecTrustSetAnchorCertificates(trust,
                                                          (__bridge CFArrayRef) @[ certs.firstObject ]);
                            SecTrustSetAnchorCertificatesOnly(trust, true);
                            SecTrustSetNetworkFetchAllowed(trust, false);
                            ok = SecTrustEvaluateWithError(trust, nullptr);
                        }
                    }
                    CFRelease(trust);
                    finish(ok);
                },
                network);
        },
        NW_PARAMETERS_DEFAULT_CONFIGURATION);
    control = nw_connection_create(nw_endpoint_create_host(server.c_str(), "39762"), params);
    nw_connection_set_queue(control, network);
    nw_connection_set_state_changed_handler(control, ^(nw_connection_state_t s, nw_error_t) {
        if (stopped)
            return;
        if (s == nw_connection_state_ready) {
            writeBytes(control, hello.bytes, hello.length);
            [hello resetBytesInRange:NSMakeRange(0, hello.length)];
            readControl();
            keepAlive = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, network);
            dispatch_source_set_timer(keepAlive, dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC),
                                      15 * NSEC_PER_SEC, NSEC_PER_SEC);
            dispatch_source_set_event_handler(keepAlive, ^{
                writeBytes(control, "ping\n", 5);
            });
            dispatch_resume(keepAlive);
        } else if (s == nw_connection_state_failed || s == nw_connection_state_waiting)
            error("Service de duel inaccessible");
    });
    nw_connection_start(control);
}
