// These controls belong to the native notebook. Help text uses a Magma Text
// element outside the navigation list, so only choices and actions take focus.
static setup::Session g_setup;
static void* g_setupHandControl=nullptr;
static unsigned g_setupHand=0;
static std::array<Handler,3> g_setupRows{};
static std::array<void*,setup::OptionCount> g_setupChoices{};

static void SetupButton(PageState& state,size_t row,Action action,const wchar_t* label) {
    auto& handler=g_setupRows[row];
    handler={g_handlerTable,&state,nullptr,action};
    Native<AddButtonFn>(0x00ca2920)(state.object,Text(label),1,&handler);
}

static bool BuildSetup(PageState& state) {
    g_setupChoices={};
    if(g_setup.step==setup::Step::Style) {
        SetTitle(state,g_setup.automatic?L"VR controls":L"Choose your play style");
        g_setupHandControl=Native<ChoiceFn>(0x008108a0)(state.object,Text(L"Weapon hand"),"SETTING_LABEL_LIST",
            "FCSE_SLOT_01",2,Choices(state,0,kWeaponHands,2),kChoiceValues,1,nullptr);
        if(!BoundValue(g_setupHandControl)) return false;
        SetValue(g_setupHandControl,g_setupHand);
        Native<VisibleFn>(0x00aa0a90)(state.cells[0][0],1);
        size_t row=0;
        if(g_setup.automatic) SetupButton(state,row++,Action::KeepSetup,setup::ContinueLabel(g_callbacks.read()));
        SetupButton(state,row++,Action::Immersive,L"Customize hands-on controls");
        SetupButton(state,row,Action::Classic,L"Customize button controls");
        return true;
    }
    const bool handling=g_setup.step==setup::Step::Handling;
    const bool classic=g_setup.selected==setup::Style::Classic;
    SetTitle(state,handling ? (classic?L"Classic weapons and hands":L"Immersive weapons and hands")
                            : (classic?L"Classic movement":L"Immersive movement"));
    unsigned row=0;
    for(const auto& field:setup::Fields) {
        if(field.page!=g_setup.step || !setup::FieldAvailable(field,g_callbacks.available)) continue;
        char slot[16];
        std::snprintf(slot,sizeof slot,"FCSE_SLOT_%02u",row+1);
        auto* control=Native<ChoiceFn>(0x008108a0)(state.object,Text(field.label),"SETTING_LABEL_LIST",slot,
            static_cast<unsigned>(field.count),Choices(state,row,field.labels,field.count),kChoiceValues,1,nullptr);
        if(!BoundValue(control)) return false;
        SetValue(control,g_setup.Draft()[field.option]);
        g_setupChoices[static_cast<size_t>(field.option)]=control;
        Native<VisibleFn>(0x00aa0a90)(state.cells[0][row++],1);
    }
    if(handling) SetupButton(state,0,Action::NextSetup,L"Next - movement and comfort");
    else SetupButton(state,0,Action::FinishSetup,L"Save and finish");
    return true;
}

static bool ReadSetupChoices(PageState& state) {
    auto draft=g_setup.Draft();
    for(const auto& field:setup::Fields) {
        auto* control=g_setupChoices[static_cast<size_t>(field.option)];
        if(!control) continue;
        unsigned value=0;
        if(!GetValue(control,value) || value>=field.count) {
            SetTitle(state,L"Check the selected value");
            return false;
        }
        draft[field.option]=value;
    }
    g_setup.Draft()=draft;
    return true;
}

static void RefreshSetup(PageState& state) {
    state.rowsValid=false;
    state.rebuild=true;
}
static void ExitSetup(PageState& state) {
    const bool automatic=g_setup.automatic;
    g_setup.Close();
    if(automatic) {
        state.pendingPage=At<void*>(state.object,0xec);
        state.rowsValid=false;
    } else RefreshSetup(state);
}
static bool SaveSetup(PageState& state,const setup::Choices* choices) {
    if(!g_callbacks.saveSetup(choices,int(g_setupHand))) {
        SetTitle(state,L"Could not save - try again");
        return false;
    }
    using setup::Option;
    if(choices) {
        const auto& v=*choices;
        LOG("notebook: play setup saved style=%s draw=%u reload=%u jam=%u use=%u melee=%u position=%u turning=%d steering=%u climb=%u sprint=%u panel=%u",
            v.style==setup::Style::Immersive?"immersive":"classic",v[Option::Draw],v[Option::Reload],v[Option::Jam],
            v[Option::Interact],v[Option::Melee],v[Option::Position],kTurningAngles[v[Option::Turning]],
            v[Option::Steering],v[Option::Climb],v[Option::Sprint],v[Option::Cinema]);
    } else LOG("notebook: play setup kept current settings");
    return true;
}
static void BackFromSetup(PageState& state) {
    if(g_setup.step==setup::Step::Style) {
        // Keeping the current settings must also work when Windows cannot write
        // the marker. The first-run offer can be tried again on the next launch.
        if(g_setup.automatic) {
            g_setupHand=g_callbacks.read()[Id::WeaponHand];
            SaveSetup(state,nullptr);
        }
        ExitSetup(state);
        return;
    }
    // Leaving a settings page never commits it. Preserve valid edits when
    // paging backward, and allow escape even if a native control did not bind.
    if(state.rowsValid) ReadSetupChoices(state);
    g_setup.step=g_setup.step==setup::Step::Comfort?setup::Step::Handling:setup::Step::Style;
    RefreshSetup(state);
}
static void SelectSetupAction(PageState& state,Action action) {
    if(action==Action::OpenSetup) {
        if(g_setup.Start(false,0)) {
            g_setupHand=g_callbacks.read()[Id::WeaponHand];
            RefreshSetup(state);
        }
        return;
    }
    if(g_setup.step==setup::Step::Style && (!GetValue(g_setupHandControl,g_setupHand) || g_setupHand>1)) {
        SetTitle(state,L"Choose a weapon hand");
        return;
    }
    if(g_setup.step==setup::Step::Style && g_setup.automatic && action==Action::KeepSetup) {
        if(SaveSetup(state,nullptr)) ExitSetup(state);
        return;
    }
    if(g_setup.step==setup::Step::Style && (action==Action::Immersive || action==Action::Classic)) {
        g_setup.Select(action==Action::Immersive?setup::Style::Immersive:setup::Style::Classic);
        RefreshSetup(state);
    } else if(g_setup.step==setup::Step::Handling && action==Action::NextSetup) {
        if(!ReadSetupChoices(state)) return;
        g_setup.step=setup::Step::Comfort;
        RefreshSetup(state);
    } else if(g_setup.step==setup::Step::Comfort && action==Action::FinishSetup) {
        if(ReadSetupChoices(state) && SaveSetup(state,&g_setup.Draft())) ExitSetup(state);
    }
}
