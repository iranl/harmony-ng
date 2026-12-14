#import <AuthenticationServices/AuthenticationServices.h>
#import <TargetConditionals.h>
#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#else
#import <UIKit/UIKit.h>
#endif

// A user-initiated request only. Apple's webcredentials entitlement controls
// which credentials are offered. The website never receives a request from us.
typedef void (*HNGCompletion)(void *, int, const void *, size_t, const void *, size_t);

@interface HNGPasswordPicker : NSObject <ASAuthorizationControllerDelegate, ASAuthorizationControllerPresentationContextProviding>
@property(nonatomic, strong) ASAuthorizationController *controller;
@property(nonatomic, strong) ASPresentationAnchor anchor;
@property(nonatomic) void *context;
@property(nonatomic) HNGCompletion completion;
@end

// The system keeps weak delegate references. Own exactly one in-flight picker,
// confined to the main queue, through success, dismissal or failure.
static HNGPasswordPicker *active;

@implementation HNGPasswordPicker
- (ASPresentationAnchor)presentationAnchorForAuthorizationController:(ASAuthorizationController *)controller {
    return self.anchor;
}

- (void)finish:(int)status credential:(ASPasswordCredential *)credential {
    if (active != self) return;
    NSData *user = [credential.user dataUsingEncoding:NSUTF8StringEncoding];
    NSData *password = [credential.password dataUsingEncoding:NSUTF8StringEncoding];
    HNGCompletion done = self.completion;
    void *context = self.context;
    self.controller.delegate = nil;
    self.controller.presentationContextProvider = nil;
    active = nil;
    done(context, status, user.bytes, user.length, password.bytes, password.length);
}

- (void)authorizationController:(ASAuthorizationController *)controller
   didCompleteWithAuthorization:(ASAuthorization *)authorization {
    ASPasswordCredential *credential = [authorization.credential isKindOfClass:ASPasswordCredential.class]
        ? (ASPasswordCredential *)authorization.credential : nil;
    [self finish:credential.password.length ? 1 : -1 credential:credential];
}

- (void)authorizationController:(ASAuthorizationController *)controller didCompleteWithError:(NSError *)error {
    BOOL cancelled = [error.domain isEqualToString:ASAuthorizationErrorDomain] && error.code == ASAuthorizationErrorCanceled;
    [self finish:cancelled ? 0 : -1 credential:nil];
}
@end

void hng_pick_password(void *context, HNGCompletion done) {
    dispatch_async(dispatch_get_main_queue(), ^{
#if TARGET_OS_OSX
        ASPresentationAnchor window = NSApp.keyWindow;
#else
        ASPresentationAnchor window = nil;
        for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
            if (scene.activationState == UISceneActivationStateForegroundActive &&
                [scene isKindOfClass:UIWindowScene.class]) {
                window = ((UIWindowScene *)scene).keyWindow;
                if (window) break;
            }
        }
#endif
        if (active || !window) {
            done(context, -1, NULL, 0, NULL, 0);
            return;
        }
        active = [HNGPasswordPicker new];
        active.anchor = window;
        active.context = context;
        active.completion = done;
        ASAuthorizationPasswordRequest *request = [[ASAuthorizationPasswordProvider new] createRequest];
        active.controller = [[ASAuthorizationController alloc] initWithAuthorizationRequests:@[request]];
        active.controller.delegate = active;
        active.controller.presentationContextProvider = active;
        [active.controller performRequests];
    });
}
