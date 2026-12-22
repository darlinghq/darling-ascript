// Copyright (C) 2026 Lubos Dolezel
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The dialogs of the Standard Additions ("display dialog", "choose folder"), shown
// with AppKit.  The component is loaded by processes that have no user interface, so
// AppKit is loaded only when a script asks for one, and nothing links against it.

#include "darling_host.h"

#import <AppKit/AppKit.h>

#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <objc/runtime.h>
#include <pthread.h>

namespace as {

namespace {

id classNamed(const char* name)
{
	return (id) objc_getClass(name);
}

NSString* string(const std::string& s)
{
	NSString* result = [(NSString*) [classNamed("NSString") alloc] initWithBytes: s.data()
		length: s.size() encoding: NSUTF8StringEncoding];
	return [result autorelease];
}

// The application object, ready to show a window, or nil when there is no display
NSApplication* application()
{
	static void* appKit = dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_NOW);
	if (!appKit || [[classNamed("NSScreen") screens] count] == 0)
		return nil;
	NSApplication* app = [classNamed("NSApplication") sharedApplication];
	// a command line tool gets windows that take the keyboard
	if ([app activationPolicy] == NSApplicationActivationPolicyProhibited)
		[app setActivationPolicy: NSApplicationActivationPolicyAccessory];
	[app activateIgnoringOtherApps: YES];
	return app;
}

// AppKit is used on the main thread only
void onMainThread(void (^block)(void))
{
	if (pthread_main_np())
		block();
	else
		dispatch_sync(dispatch_get_main_queue(), block);
}

UIStatus runAlert(const DialogRequest& request, DialogReply& reply)
{
	NSApplication* app = application();
	if (!app)
		return UIStatus::Unavailable;

	NSAlert* alert = [[[classNamed("NSAlert") alloc] init] autorelease];
	if (request.title.empty()) {
		[alert setMessageText: string(request.text)];
	} else {
		[alert setMessageText: string(request.title)];
		[alert setInformativeText: string(request.text)];
	}
	if (request.icon == DialogRequest::Stop)
		[alert setAlertStyle: (NSAlertStyle) NSCriticalAlertStyle];

	// NSAlert lays buttons out from the right, the dialog's list reads from the left
	int count = (int) request.buttons.size();
	for (int k = count; k >= 1; k--) {
		NSButton* button = [alert addButtonWithTitle: string(request.buttons[k - 1])];
		[button setKeyEquivalent: k == request.defaultButton ? @"\r" : k == request.cancelButton ? @"\033" : @""];
	}

	NSTextField* field = nil;
	if (request.hasAnswer) {
		id fieldClass = classNamed(request.hiddenAnswer ? "NSSecureTextField" : "NSTextField");
		field = [[[fieldClass alloc] initWithFrame: NSMakeRect(0, 0, 300, 24)] autorelease];
		[field setStringValue: string(request.answer)];
		[alert setAccessoryView: field];
	}

	if (request.giveUpSeconds > 0)
		[app performSelector: @selector(abortModal) withObject: nil afterDelay: request.giveUpSeconds
			inModes: [classNamed("NSArray") arrayWithObject: @"NSModalPanelRunLoopMode"]];
	NSInteger response = [alert runModal];
	if (request.giveUpSeconds > 0)
		[classNamed("NSObject") cancelPreviousPerformRequestsWithTarget: app selector: @selector(abortModal) object: nil];

	NSInteger index = response - NSAlertFirstButtonReturn;
	// an alert without buttons of ours has the one AppKit adds
	reply.button = index >= 0 && index < count ? count - (int) index : 0;
	if (field)
		reply.answer = [[field stringValue] UTF8String];
	[[alert window] orderOut: nil];
	return UIStatus::Done;
}

UIStatus runOpenPanel(const ChooseFolderRequest& request, std::vector<std::string>& paths)
{
	if (!application())
		return UIStatus::Unavailable;

	NSOpenPanel* panel = [classNamed("NSOpenPanel") openPanel];
	[panel setCanChooseFiles: NO];
	[panel setCanChooseDirectories: YES];
	[panel setAllowsMultipleSelection: request.multiple];
	[panel setShowsHiddenFiles: request.invisibles];
	[panel setTreatsFilePackagesAsDirectories: request.packageContents];
	if (!request.prompt.empty())
		[panel setMessage: string(request.prompt)];
	if (!request.defaultLocation.empty())
		[panel setDirectoryURL: [classNamed("NSURL") fileURLWithPath: string(request.defaultLocation)]];

	NSInteger response = [panel runModal];
	[panel orderOut: nil];
	if (response != NSOKButton)
		return UIStatus::Cancelled;
	for (NSURL* url in [panel URLs])
		paths.push_back([[url path] UTF8String]);
	return UIStatus::Done;
}

} // namespace

UIStatus DarlingHost::displayDialog(const DialogRequest& request, DialogReply& reply)
{
	__block UIStatus status = UIStatus::Unavailable;
	const DialogRequest* r = &request;
	DialogReply* out = &reply;
	onMainThread(^{
		@autoreleasepool {
			status = runAlert(*r, *out);
		}
	});
	return status;
}

UIStatus DarlingHost::chooseFolder(const ChooseFolderRequest& request, std::vector<std::string>& paths)
{
	__block UIStatus status = UIStatus::Unavailable;
	const ChooseFolderRequest* r = &request;
	std::vector<std::string>* out = &paths;
	onMainThread(^{
		@autoreleasepool {
			status = runOpenPanel(*r, *out);
		}
	});
	return status;
}

} // namespace as
